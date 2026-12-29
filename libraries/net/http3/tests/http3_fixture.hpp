// http3's tests: a server_connection on the server side of quic's in-memory harness
// (vtr/quic/testing/harness.hpp: two QUIC connections on a seeded link), and a scripted
// client on the other side that writes raw HTTP/3 and reads back everything it is sent.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/http3/connection.hpp>
#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/quic/varint.hpp>
#include <vtr/testing/testing.hpp>

namespace http3_fixture {

namespace h3 = vtr::http3;
namespace qp = vtr::qpack;
namespace qt = vtr::quic::testing;
using vtr::quic::stream_id;

inline std::vector<std::byte> text(std::string_view s) {
  const auto* p = reinterpret_cast<const std::byte*>(s.data());
  return {p, p + s.size()};
}
inline std::string as_text(std::span<const std::byte> b) {
  return {reinterpret_cast<const char*>(b.data()), b.size()};
}
inline std::vector<std::byte> varint(std::uint64_t v) {
  std::vector<std::byte> out(vtr::quic::varint_size(v));
  vtr::quic::put_varint_at(out.data(), v, out.size());
  return out;
}
inline std::vector<std::byte> cat(std::initializer_list<std::vector<std::byte>> parts) {
  std::vector<std::byte> out;
  for (const auto& p : parts)
    out.insert(out.end(), p.begin(), p.end());
  return out;
}
// A whole frame.
inline std::vector<std::byte> frame(std::uint64_t type, const std::vector<std::byte>& payload) {
  return cat({varint(type), varint(payload.size()), payload});
}

// A parsed frame from what the client received.
struct got_frame {
  std::uint64_t type;
  std::vector<std::byte> payload;
};

// The client's view: a QPACK decoder for responses (with a table when `client_capacity`),
// an encoder for requests (static only unless set up), and every stream's bytes. `Storage`
// is both QUIC connections': its stream buffer is each stream's receive window and send
// queue.
template <class Storage = vtr::quic::connection_storage<32, 8192, 4096, 64>>
struct basic_fixture {
  explicit basic_fixture(h3::config cfg = {}, std::uint64_t seed = 1, qt::link_config link = {},
                         std::uint64_t client_capacity = 4096)
      : net(qt::harness_options{.seed = seed, .link = link}), client_capacity_(client_capacity),
        dec_bytes(client_capacity), dec_slots(client_capacity / 32), scratch(client_capacity),
        enc_bytes(4096), enc_slots(128), records(16) {
    net.scfg->max_streams_bidi = 12; // the lossy case's ten requests at once
    net.scfg->max_streams_uni = 8;   // the client's three, and the extra ones tests open
    net.ccfg->max_streams_uni = 4;
    net.reconfigure_server();
    dec_table.emplace(dec_bytes, dec_slots);
    dec.emplace(*dec_table, scratch);
    enc_table.emplace(enc_bytes, enc_slots);
    enc.emplace(*enc_table, records);
    server.emplace(net.server, memory, cfg);
  }

  // Slots for the server's 8 + 8 peer streams and its three own, and the client's.
  qt::basic_harness<Storage> net;
  vtr::alloc::arena_memory memory{.page_bytes = 1024};
  std::uint64_t client_capacity_;
  std::vector<char> dec_bytes;
  std::vector<qp::dynamic_table::slot> dec_slots;
  std::vector<char> scratch;
  std::optional<qp::dynamic_table> dec_table;
  std::optional<qp::decoder> dec;
  std::vector<char> enc_bytes;
  std::vector<qp::dynamic_table::slot> enc_slots;
  std::vector<qp::section_record> records;
  std::optional<qp::dynamic_table> enc_table;
  std::optional<qp::encoder> enc;
  std::optional<h3::server_connection> server;

  // What the client has received, per stream; the streams' ends; resets and stops.
  std::map<stream_id, std::vector<std::byte>> received;
  std::map<stream_id, bool> fin;
  std::map<stream_id, std::uint64_t> reset_code, stop_code;
  // Bytes the client wrote that QUIC has not taken yet, per stream, and whether a FIN
  // follows them.
  std::map<stream_id, std::vector<std::byte>> pending;
  std::map<stream_id, bool> pending_fin;
  // Requests the server offered, and the handler that answers them (none: left offered).
  std::vector<stream_id> offered;
  std::function<void(stream_id)> handler;
  // Claimed requests whose streams the peer reset or stopped (event_kind::reset).
  std::vector<stream_id> resets;
  // Pulled bodies with input to read (event_kind::body), as poll reported them.
  std::vector<stream_id> bodies;
  // Streams the client does not read, so it gives the server no more credit on them.
  std::set<stream_id> unread;

  // Moves the QUIC events on: the server's into the server_connection (and its requests
  // to the handler), the client's into `received`.
  void pump() {
    vtr::quic::event e;
    while (net.server.poll_event(e))
      server->on_quic_event(e);
    h3::event ev;
    while (server->poll(ev))
      if (ev.kind == h3::event_kind::request) {
        offered.push_back(ev.stream);
        if (handler)
          handler(ev.stream);
      } else if (ev.kind == h3::event_kind::reset) {
        resets.push_back(ev.stream);
      } else if (ev.kind == h3::event_kind::body) {
        bodies.push_back(ev.stream);
      }
    while (net.client.poll_event(e)) {
      if (e.kind == vtr::quic::event_kind::stream_reset)
        reset_code[e.stream] = e.code;
      if (e.kind == vtr::quic::event_kind::stop_sending)
        stop_code[e.stream] = e.code;
      if (e.kind != vtr::quic::event_kind::readable || unread.count(e.stream) != 0)
        continue;
      for (;;) {
        std::byte buf[2048];
        bool f = false;
        const auto r = net.client.read(e.stream, buf, f);
        if (!r)
          break;
        auto& into = received[e.stream];
        into.insert(into.end(), buf, buf + *r);
        if (f)
          fin[e.stream] = true;
        if (*r == 0)
          break;
      }
    }
    for (auto& [id, bytes] : pending) {
      if (bytes.empty() && !pending_fin[id])
        continue;
      const bool end = pending_fin[id];
      const auto w = net.client.write(id, bytes,
                                      end ? vtr::io::write_option::flush_and_shutdown_write
                                          : vtr::io::write_option::flush);
      if (!w)
        continue;
      bytes.erase(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(*w));
      if (bytes.empty())
        pending_fin[id] = false;
    }
  }
  bool run(const std::function<bool()>& done, vtr::quic::duration limit = vtr::time::seconds(10)) {
    return net.run_until(
        [&] {
          pump();
          return done();
        },
        limit);
  }
  // Steps the link through every event due within `limit` of virtual time, never jumping
  // the clock past it (an idle connection's next event is its idle timeout).
  void settle(vtr::quic::duration limit = vtr::time::milliseconds(200)) {
    const auto end = net.now + limit;
    for (int i = 0; i < 100'000; ++i) {
      pump();
      (void)net.flush();
      auto next = std::min(net.client.next_timeout(), net.server.next_timeout());
      for (const auto& p : net.wire)
        next = std::min(next, p.at);
      if (next > end || !net.step())
        return;
    }
    const bool went_quiet = false; // the link kept events due for 100'000 steps
    REQUIRE(went_quiet);
  }

  void send(stream_id id, const std::vector<std::byte>& bytes, bool end = false) {
    auto& p = pending[id];
    p.insert(p.end(), bytes.begin(), bytes.end());
    if (end)
      pending_fin[id] = true;
    pump();
  }
  stream_id open(vtr::quic::stream_kind kind) {
    const auto id = net.client.open_stream(kind);
    REQUIRE(id.has_value());
    return *id;
  }

  // The handshake, then the client's control stream with `settings_payload` as its first
  // frame's payload (nullopt: the client's own SETTINGS), and its encoder and decoder
  // streams.
  stream_id control = 0, encoder_stream = 0, decoder_stream = 0;
  bool start(bool client_streams = true) {
    if (net.server.state() != vtr::quic::conn_state::established && !net.handshake())
      return false;
    pump();
    if (!client_streams)
      return true;
    control = open(vtr::quic::stream_kind::uni);
    h3::settings ours{.qpack_max_table_capacity = client_capacity_, .qpack_blocked_streams = 8};
    std::vector<std::byte> s(h3::settings_frame_size(ours));
    h3::write_settings(s.data(), ours);
    send(control, cat({varint(h3::stream_type::control), s}));
    encoder_stream = open(vtr::quic::stream_kind::uni);
    send(encoder_stream, varint(h3::stream_type::qpack_encoder));
    decoder_stream = open(vtr::quic::stream_kind::uni);
    send(decoder_stream, varint(h3::stream_type::qpack_decoder));
    return run([&] { return server->peer_settings_received(); });
  }

  // A field section of `fields`, through the client's encoder; its instructions are
  // returned in `out_instructions`.
  std::vector<std::byte>
  section(stream_id id, std::initializer_list<std::pair<std::string_view, std::string_view>> fields,
          std::vector<std::byte>* out_instructions = nullptr) {
    std::vector<std::byte> lines, ins;
    enc->begin_section(id);
    for (const auto& [name, value] : fields) {
      const std::size_t room = qp::encoder::max_line_size(name, value);
      const std::size_t at = lines.size(), at_ins = ins.size();
      lines.resize(at + room);
      ins.resize(at_ins + room);
      const qp::written w = enc->encode(lines.data() + at, ins.data() + at_ins, name, value);
      lines.resize(at + w.section);
      ins.resize(at_ins + w.stream);
    }
    std::vector<std::byte> prefix(qp::encoder::max_prefix_size);
    prefix.resize(enc->end_section(prefix.data()));
    if (out_instructions)
      *out_instructions = ins;
    return cat({prefix, lines});
  }
  std::vector<std::byte>
  headers(stream_id id,
          std::initializer_list<std::pair<std::string_view, std::string_view>> fields) {
    return frame(h3::frame_type::headers, section(id, fields));
  }
  // A GET of `path` on a new request stream, ended.
  stream_id get(std::string_view path) {
    const stream_id id = open(vtr::quic::stream_kind::bidi);
    send(id,
         headers(id, {{":method", "GET"},
                      {":scheme", "https"},
                      {":authority", "example.com"},
                      {":path", path}}),
         true);
    return id;
  }

  // The server's unidirectional streams by type, once their first octet arrived.
  std::optional<stream_id> server_stream(std::uint64_t type) const {
    for (const auto& [id, bytes] : received)
      if (vtr::quic::is_uni(id) && vtr::quic::is_server_initiated(id) && !bytes.empty() &&
          static_cast<std::uint64_t>(bytes[0]) == type)
        return id;
    return std::nullopt;
  }

  // Frames of what arrived on `id` (after `skip` octets: a uni stream's type).
  std::vector<got_frame> frames(stream_id id, std::size_t skip = 0) const {
    std::vector<got_frame> out;
    const auto it = received.find(id);
    if (it == received.end())
      return out;
    std::span<const std::byte> in(it->second);
    in = in.subspan(std::min(skip, in.size()));
    h3::frame_reader r;
    while (!in.empty()) {
      const h3::frame_piece p = r.next(in);
      in = in.subspan(p.used);
      if (p.what == h3::frame_piece::kind::more)
        break;
      if (p.what == h3::frame_piece::kind::header)
        out.push_back({p.type, {}});
      else
        out.back().payload.insert(out.back().payload.end(), p.bytes.begin(), p.bytes.end());
    }
    return out;
  }

  // The response on `id`: its status and fields, decoded after the server's encoder
  // stream (everything that arrived) is applied; its body. Empty status: none yet.
  struct response {
    std::string status;
    std::map<std::string, std::string> fields;
    std::map<std::string, std::string> trailers; // a trailing HEADERS frame's
    std::size_t trailer_sections = 0;            // HEADERS frames after the head
    std::string body;
    bool blocked = false;
  };
  std::size_t encoder_applied = 1; // octets of the server's encoder stream applied
  response read_response(stream_id id) {
    response got;
    if (const auto es = server_stream(h3::stream_type::qpack_encoder)) {
      const auto& bytes = received[*es];
      const auto used =
          dec->on_encoder_stream(std::span<const std::byte>(bytes).subspan(encoder_applied));
      REQUIRE(used.has_value());
      encoder_applied += *used;
    }
    for (const got_frame& f : frames(id)) {
      if (f.type == h3::frame_type::headers) {
        std::vector<char> out(4096);
        std::vector<qp::field_line> lines(64);
        const auto d = dec->decode(f.payload, {out, lines, ~std::uint64_t{0}});
        REQUIRE(d.has_value());
        if (d->blocked) {
          got.blocked = true;
          return got;
        }
        const bool trailing = !got.status.empty(); // a HEADERS after the head
        got.trailer_sections += trailing ? 1 : 0;
        for (std::size_t i = 0; i < d->count; ++i) {
          if (trailing)
            got.trailers[std::string(lines[i].name)] = std::string(lines[i].value);
          else if (lines[i].name == ":status")
            got.status = std::string(lines[i].value);
          else
            got.fields[std::string(lines[i].name)] = std::string(lines[i].value);
        }
      } else if (f.type == h3::frame_type::data) {
        got.body += as_text(f.payload);
      }
    }
    return got;
  }

  // Each octet of `bytes` on `id` in a STREAM frame of its own, the link settled between
  // them, so the server reads it an octet at a time; `end` after the last.
  void trickle(stream_id id, const std::vector<std::byte>& bytes, bool end = false) {
    for (std::size_t i = 0; i < bytes.size(); ++i) {
      send(id, {bytes[i]}, end && i + 1 == bytes.size());
      settle(vtr::time::milliseconds(20));
    }
  }
};
using fixture = basic_fixture<>;

// Answers every request 200 with its path as the body and an x-method field.
template <class Storage>
void echo_path(basic_fixture<Storage>& fx) {
  fx.handler = [&fx](stream_id id) {
    const auto* head = fx.server->request_head(id);
    REQUIRE(head != nullptr);
    const vtr::http::field extra[] = {{"x-method", head->method}};
    CHECK(fx.server->respond(id, 200, extra, text(head->target)));
  };
}

// Whether the server closed the connection with `e`, as an application error.
template <class Storage>
bool closed_with(basic_fixture<Storage>& fx, h3::error_code e) {
  const bool done = fx.run([&] { return fx.server->closed(); });
  return done && fx.server->close_code() == e &&
         fx.net.server.close_reason().code == static_cast<std::uint64_t>(e) &&
         fx.net.server.close_reason().app;
}

} // namespace http3_fixture
