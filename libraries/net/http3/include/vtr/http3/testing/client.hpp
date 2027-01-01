// A small HTTP/3 client for tests and twins (hosted only: std::string and std::vector), run as the
// application of a client quic::connection (quic::driver::run calls it each turn): once the
// handshake is confirmed (or before, `at_once`) it opens its control stream (SETTINGS: no QPACK
// table, so every response's section is static references and literals) and its QPACK streams, then
// sends each queued request on a stream of its own, all at once, and reads each response to its
// stream's end. It closes the connection (code 0) once every request has its answer, when
// `close_when_done`.
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/http3/frame.hpp>
#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/varint.hpp>

namespace vtr::http3::testing {

// One request and what came back.
struct exchange {
  std::string method = "GET";
  std::string path = "/";
  std::string authority = "vtr";
  std::vector<std::pair<std::string, std::string>> fields; // lowercase names
  std::string body;
  // Sent after the body as a trailing HEADERS frame (none when empty).
  std::vector<std::pair<std::string, std::string>> trailers;
  bool open_ended = false; // the request's stream is left open after its frames (no FIN)
  // How many octets of its stream go (frames included): a client that sends slowly, or stops in
  // the middle. The caller raises it to send on.
  std::size_t send_budget = ~std::size_t{0};
  // What came back: the status (0 until a HEADERS frame decoded), the response's fields,
  // its body; `done` at the stream's end or reset (`reset`, `reset_code`), or at the
  // server's STOP_SENDING with a code other than H3_NO_ERROR, whose code `stop_code` keeps
  // (0: none; with H3_NO_ERROR the response is still read, RFC 9114 4.1.2).
  std::uint64_t stop_code = 0;
  std::uint16_t status = 0;
  std::vector<std::pair<std::string, std::string>> response_fields;
  std::vector<std::pair<std::string, std::string>> response_trailers; // a trailing HEADERS
  std::string response_body;
  std::size_t data_frames = 0;
  std::size_t received = 0; // octets of the response's stream read so far (frames included)
  bool done = false;
  bool reset = false;
  std::uint64_t reset_code = 0;
  bool malformed = false; // a frame or section the client could not read
  // The value of a response field, or "" (first match).
  [[nodiscard]] std::string field(std::string_view name) const {
    for (const auto& [n, v] : response_fields)
      if (n == name)
        return v;
    return {};
  }
};

// The client application (the header comment).
class client {
public:
  std::deque<exchange> requests; // append before or while it runs; read once done
  bool close_when_done = true;
  // It sends with its Finished, as browsers do, and not only once the handshake is confirmed.
  bool at_once = false;
  // What its SETTINGS say. It can't read an answer that refers to a QPACK table of its own.
  settings offers{};
  // Response octets (frames included) it still reads, each read taking from it: a slow or
  // stalled client, whose QUIC credit then closes. The caller raises it to read on.
  std::size_t read_budget = ~std::size_t{0};
  // The stream identifiers of the server's GOAWAY frames, in the order received.
  std::vector<std::uint64_t> goaways;

  [[nodiscard]] bool all_done() const {
    for (const exchange& x : requests)
      if (!x.done)
        return false;
    return true;
  }
  [[nodiscard]] bool closed() const { return closed_; }
  // Request octets (frames included) not yet taken by QUIC: what the server's credit holds
  // back.
  [[nodiscard]] std::size_t unsent() const {
    std::size_t n = 0;
    for (const outgoing& o : queue_)
      n += o.bytes.size();
    return n;
  }

  void operator()(quic::connection& c) {
    quic::event e;
    while (c.poll_event(e)) {
      if (e.kind == quic::event_kind::stream_reset) { // read, or QUIC keeps the stream
        bool fin = false;
        (void)c.read(e.stream, {}, fin);
      }
      if (e.kind == quic::event_kind::stream_reset || e.kind == quic::event_kind::stop_sending)
        for (auto& [id, x] : open_) {
          if (id != e.stream)
            continue;
          const bool stopped = e.kind == quic::event_kind::stop_sending;
          if (stopped)
            x->stop_code = e.code;
          if (!x->done && !(stopped && e.code == code(error_code::no_error))) {
            x->done = x->reset = true;
            x->reset_code = e.code;
          }
        }
      if (e.kind == quic::event_kind::closed)
        closed_ = true;
    }
    if (closed_ ||
        !(at_once ? c.state() == quic::conn_state::established : c.handshake_confirmed()))
      return;
    if (!started_ && !start(c))
      return;
    flush(c);
    for (exchange& x : requests)
      if (!x.done && !sent(x))
        send(c, x);
    read(c);
    if (close_when_done && all_done() && !requests.empty() && !closed_) {
      c.close(0);
      closed_ = true;
    }
  }

private:
  struct outgoing {
    quic::stream_id id;
    std::vector<std::byte> bytes;
    bool fin;
    exchange* of = nullptr; // whose send_budget bounds it; null for our own streams
  };

  static void put_varint(std::vector<std::byte>& out, std::uint64_t v) {
    const std::size_t n = quic::varint_size(v);
    const std::size_t at = out.size();
    out.resize(at + n);
    quic::put_varint_at(out.data() + at, v, n);
  }
  static void put_frame(std::vector<std::byte>& out, std::uint64_t type,
                        std::span<const std::byte> payload) {
    put_varint(out, type);
    put_varint(out, payload.size());
    out.insert(out.end(), payload.begin(), payload.end());
  }

  bool start(quic::connection& c) {
    const auto control = c.open_stream(quic::stream_kind::uni);
    const auto enc = c.open_stream(quic::stream_kind::uni);
    const auto dec = c.open_stream(quic::stream_kind::uni);
    if (!control || !enc || !dec)
      return false;
    std::vector<std::byte> s;
    put_varint(s, stream_type::control);
    const std::size_t at = s.size();
    s.resize(at + settings_frame_size(offers));
    write_settings(s.data() + at, offers);
    queue_.push_back({*control, std::move(s), false});
    std::vector<std::byte> e, d;
    put_varint(e, stream_type::qpack_encoder);
    put_varint(d, stream_type::qpack_decoder);
    queue_.push_back({*enc, std::move(e), false});
    queue_.push_back({*dec, std::move(d), false});
    started_ = true;
    return true;
  }

  bool sent(const exchange& x) const {
    for (const auto& [id, p] : open_)
      if (p == &x)
        return true;
    return false;
  }

  void send(quic::connection& c, exchange& x) {
    const auto id = c.open_stream(quic::stream_kind::bidi);
    if (!id)
      return; // past the server's stream limit: the next turn tries again
    std::vector<std::pair<std::string_view, std::string_view>> lines = {{":method", x.method},
                                                                        {":scheme", "https"},
                                                                        {":authority", x.authority},
                                                                        {":path", x.path}};
    for (const auto& [n, v] : x.fields)
      lines.emplace_back(n, v);
    std::vector<std::byte> out;
    put_frame(out, frame_type::headers, encode(*id, lines));
    if (!x.body.empty())
      put_frame(out, frame_type::data, std::as_bytes(std::span(x.body.data(), x.body.size())));
    if (!x.trailers.empty()) {
      lines.clear();
      for (const auto& [n, v] : x.trailers)
        lines.emplace_back(n, v);
      put_frame(out, frame_type::headers, encode(*id, lines));
    }
    queue_.push_back({*id, std::move(out), !x.open_ended, &x});
    open_.emplace_back(*id, &x);
    flush(c);
  }

  // A field section of `lines` for stream `id`.
  std::vector<std::byte>
  encode(quic::stream_id id,
         const std::vector<std::pair<std::string_view, std::string_view>>& lines) {
    std::vector<std::byte> section(qpack::encoder::max_prefix_size), ins;
    std::vector<std::byte> body;
    encoder_.begin_section(id);
    for (const auto& [n, v] : lines) {
      const std::size_t room = qpack::encoder::max_line_size(n, v);
      const std::size_t at = body.size();
      body.resize(at + room);
      ins.resize(room);
      const qpack::written w = encoder_.encode(body.data() + at, ins.data(), n, v);
      body.resize(at + w.section);
    }
    section.resize(encoder_.end_section(section.data()));
    section.insert(section.end(), body.begin(), body.end());
    return section;
  }

  void flush(quic::connection& c) {
    for (auto it = queue_.begin(); it != queue_.end();) {
      std::span<const std::byte> now = it->bytes;
      if (it->of != nullptr && it->of->send_budget < now.size())
        now = now.first(it->of->send_budget);
      const bool rest = now.size() < it->bytes.size();
      if (rest && now.empty()) {
        ++it;
        continue;
      }
      const auto w = c.write(it->id, now, it->fin && !rest ? io::flush | io::end : io::flush);
      if (!w) {
        ++it;
        continue;
      }
      if (it->of != nullptr)
        it->of->send_budget -= *w;
      it->bytes.erase(it->bytes.begin(), it->bytes.begin() + static_cast<std::ptrdiff_t>(*w));
      if (it->bytes.empty())
        it = queue_.erase(it);
      else
        ++it;
    }
  }

  void read(quic::connection& c) {
    for (auto& [id, x] : open_) {
      if (x->done)
        continue;
      auto& in = input_[id];
      while (read_budget != 0) {
        std::byte buf[4096];
        bool fin = false;
        const auto r = c.read(id, std::span(buf).first(std::min(sizeof buf, read_budget)), fin);
        if (!r)
          break;
        read_budget -= *r;
        in.insert(in.end(), buf, buf + *r);
        x->received += *r;
        if (fin) {
          parse(in, *x);
          x->done = true;
          break;
        }
        if (*r == 0)
          break;
      }
    }
    // The server's unidirectional streams are read; its control stream's GOAWAYs are kept,
    // the rest dropped (its SETTINGS included).
    for (quic::stream_id id = 3; id < 3 + 4 * 8; id += 4) {
      bool more = false;
      for (;;) {
        std::byte buf[512];
        bool fin = false;
        const auto r = c.read(id, buf, fin);
        if (!r || *r == 0)
          break;
        auto& in = uni_in_[id];
        if (in.size() < 64 * 1024) // a control stream's frames; the QPACK streams' capped
          in.insert(in.end(), buf, buf + *r);
        more = true;
      }
      if (more)
        read_control(uni_in_[id]);
    }
  }

  // Re-reads a server stream's octets: when it is the control stream (type 0x00, RFC 9114
  // 6.2.1), `goaways` becomes the identifiers of its GOAWAY frames in order.
  void read_control(const std::vector<std::byte>& in) {
    quic::reader head(in);
    std::uint64_t kind = 0;
    if (!head.varint(kind) || kind != 0)
      return;
    std::span<const std::byte> rest = head.rest();
    std::vector<std::uint64_t> seen;
    frame_reader reader;
    std::vector<std::byte> payload;
    std::uint64_t type = 0;
    while (!rest.empty()) {
      const frame_piece p = reader.next(rest);
      rest = rest.subspan(p.used);
      if (p.what == frame_piece::kind::more)
        break;
      if (p.what == frame_piece::kind::header) {
        type = p.type;
        payload.clear();
      } else {
        payload.insert(payload.end(), p.bytes.begin(), p.bytes.end());
      }
      if (!p.last || type != frame_type::goaway)
        continue;
      quic::reader body(payload);
      std::uint64_t id = 0;
      if (body.varint(id))
        seen.push_back(id);
    }
    goaways = std::move(seen);
  }

  void parse(const std::vector<std::byte>& in, exchange& x) {
    frame_reader reader;
    std::span<const std::byte> rest(in);
    std::vector<std::byte> payload;
    std::uint64_t type = 0;
    while (!rest.empty()) {
      const frame_piece p = reader.next(rest);
      rest = rest.subspan(p.used);
      if (p.what == frame_piece::kind::more) {
        x.malformed = true;
        return;
      }
      if (p.what == frame_piece::kind::header) {
        type = p.type;
        payload.clear();
      } else {
        payload.insert(payload.end(), p.bytes.begin(), p.bytes.end());
      }
      if (!p.last)
        continue;
      if (type == frame_type::headers) {
        const bool trailing = x.status != 0; // a HEADERS after the head: its trailers
        std::vector<char> bytes(16384);
        std::vector<qpack::field_line> fields(128);
        const auto d = decoder_.decode(payload, {bytes, fields, ~std::uint64_t{0}});
        if (!d || d->blocked) {
          x.malformed = true;
          return;
        }
        for (std::size_t i = 0; i < d->count; ++i) {
          const std::string name(fields[i].name), value(fields[i].value);
          if (trailing)
            x.response_trailers.emplace_back(name, value);
          else if (name == ":status")
            x.status = static_cast<std::uint16_t>(std::stoi(value));
          else
            x.response_fields.emplace_back(name, value);
        }
      } else if (type == frame_type::data) {
        x.response_body.append(reinterpret_cast<const char*>(payload.data()), payload.size());
        ++x.data_frames;
      }
    }
  }

  qpack::dynamic_table enc_table_{{}, {}}, dec_table_{{}, {}};
  qpack::encoder encoder_{enc_table_, {}};
  qpack::decoder decoder_{dec_table_, {}};
  std::vector<outgoing> queue_;
  std::vector<std::pair<quic::stream_id, exchange*>> open_;
  std::map<quic::stream_id, std::vector<std::byte>> input_;  // each response, until its end
  std::map<quic::stream_id, std::vector<std::byte>> uni_in_; // each server stream's octets
  bool started_ = false;
  bool closed_ = false;
};

} // namespace vtr::http3::testing
