// HTTP/2 client over any io::byte_stream and io::timer_service (decision 0048): cleartext
// with prior knowledge (RFC 9113 3.3; the preface is sent first), one connection, several
// requests multiplexed on it. exchange() sends a batch of requests at once (as many at a
// time as the server's SETTINGS_MAX_CONCURRENT_STREAMS allows), their bodies under flow
// control and RFC 9218 priority, and collects every response into caller storage. The
// connection stays open between batches until close() or a failure.
//
// Memory: the connection storage (`Storage`, in the client), two buffers from `pool` (input
// and output, each at least max_frame_size + 9 octets), the caller's response storage
// (each response's body storage, and its arena for the fields and trailers).
// Frames: exchange() and close(), one write_all per flush, from the default pool.
#pragma once

#include <cstring>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http2/connection.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http2 {

struct client_config {
  config protocol{};                                // its side is taken as client
  time::duration read_timeout = time::seconds(30);  // each read while responses are due
  time::duration write_timeout = time::seconds(30); // each write

  // Refuses a protocol config that is not valid and a timeout that is not positive.
  // exchange() sends nothing for a config that is not valid: it returns false with every
  // response `failed`.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return protocol.valid() && read_timeout > time::duration{} && write_timeout > time::duration{};
  }
};

struct client_stats {
  std::uint64_t requests = 0, responses = 0, interim = 0, resets = 0, refused = 0, timeouts = 0;
  http2::stats protocol;
};

struct client_request {
  std::string_view method = "GET", scheme = "http", authority{}, path = "/";
  std::span<const http::field> fields{};
  std::span<const std::byte> body{};
  std::string_view priority{}; // a Priority field value (RFC 9218), sent when not empty
};

enum class outcome : std::uint8_t {
  pending,
  complete,  // the whole response arrived
  reset,     // the server reset the stream (`code`), or it was malformed (PROTOCOL_ERROR)
  refused,   // not processed: REFUSED_STREAM, above a GOAWAY, or no stream could be opened
  too_large, // the response's fields were over max_header_list_size, or the response's
             // arena could not hold them (the stream was reset)
  failed,    // the connection failed
};

struct client_response {
  std::uint16_t status = 0;
  std::span<std::byte> body_storage; // the caller's; a longer body sets `truncated`
  std::size_t body_size = 0;
  // The caller's arena, which must outlive the exchange: the response's fields and
  // trailers are copied there, names, values and entries, and stay valid for as long as the
  // caller keeps its memory. One whose memory refuses them fails the response (too_large,
  // the stream reset), as does none (nullptr) for a response with fields: nothing is
  // truncated.
  alloc::arena* arena = nullptr;
  std::span<const http::field> fields, trailers;
  bool truncated = false; // the body was longer than body_storage
  outcome result = outcome::pending;
  error_code code = error_code::no_error;
  std::uint32_t stream = 0;
  std::size_t sent = 0; // request body bytes sent
  // When it completed, counted from 1 among its exchange's responses (0 until then): the
  // order its stream ended in, which interleaved streams need not keep.
  std::uint32_t order = 0;
};

template <io::byte_stream Stream, io::timer_service Timers, class Storage = connection_storage<16>>
class client {
public:
  client(Stream& s, Timers& t, buffer_pool& pool, const client_config& cfg,
         client_stats& stats) noexcept
      : s_(&s), t_(&t), cfg_(&cfg), stats_(&stats), pcfg_(make(cfg)),
        c_(pcfg_, storage_.view(), stats.protocol), in_(pool.try_acquire()),
        out_(pool.try_acquire()) {}
  client(const client&) = delete;

  // Sends every request and waits for every response; false when the connection failed
  // (the responses not complete say `failed`) or has no buffers.
  vtr::task<bool> exchange(std::span<const client_request> rq, std::span<client_response> rs);
  // GOAWAY, then the stream is shut down and closed.
  vtr::task<void> close();
  [[nodiscard]] const connection& protocol() const noexcept { return c_; }

private:
  static config make(const client_config& cfg) noexcept {
    config c = cfg.protocol;
    c.side = role::client;
    return c;
  }
  bool start(const client_request& r, client_response& out) noexcept;
  void on_event(const event& ev, std::span<client_response> rs) noexcept;
  // The response's stream ended: complete, its order one past the completed ones in `rs`.
  void complete(client_response& r, std::span<client_response> rs) noexcept {
    std::uint32_t done = 0;
    for (const client_response& x : rs)
      done += x.result == outcome::complete ? 1 : 0;
    r.result = outcome::complete;
    r.order = done + 1;
    ++stats_->responses;
  }
  // Copies a field section's fields (or trailers) into the response's arena; false when
  // it is full.
  bool put_fields(client_response& r, const event& ev) noexcept;
  vtr::task<bool> flush();

  Stream* s_;
  Timers* t_;
  const client_config* cfg_;
  client_stats* stats_;
  config pcfg_;
  Storage storage_{};
  connection c_;
  vtr::lease in_, out_;
};

template <io::byte_stream Stream, io::timer_service Timers, class Storage>
bool client<Stream, Timers, Storage>::start(const client_request& r,
                                            client_response& out) noexcept {
  http::field pseudo[4];
  std::size_t np = 0;
  pseudo[np++] = {":method", r.method};
  if (r.method != "CONNECT") {
    pseudo[np++] = {":scheme", r.scheme};
    pseudo[np++] = {":path", r.path};
  }
  if (!r.authority.empty())
    pseudo[np++] = {":authority", r.authority};
  // The request's fields, then its Priority field.
  http::field all[64];
  if (r.fields.size() >= 64) {
    out.result = outcome::failed;
    return true;
  }
  std::size_t n = 0;
  for (const auto& f : r.fields) {
    // A Host field must agree with :authority (RFC 9113 8.3.1).
    if (http::iequal(f.name, "host") && !r.authority.empty() && f.value != r.authority) {
      out.result = outcome::failed;
      return true;
    }
    all[n++] = f;
  }
  if (!r.priority.empty())
    all[n++] = {"priority", r.priority};
  const header_list hl{{pseudo, np}, {}, {all, n}};
  std::uint32_t id = 0;
  auto w = c_.write_request(hl, r.body.empty(), out_.spare(), id);
  if (!w) {
    // Wait for room (a flush) or for a stream to finish; otherwise it cannot be sent.
    if ((w.error() == send_error::no_room && out_.size() > 0) ||
        (w.error() == send_error::refused && c_.active_streams() > 0))
      return false;
    out.result = w.error() == send_error::refused ? outcome::refused : outcome::failed;
    if (out.result == outcome::refused)
      ++stats_->refused;
    return true;
  }
  out_.commit(static_cast<std::uint32_t>(*w));
  ++stats_->requests;
  out.stream = id;
  if (!r.body.empty())
    c_.set_pending(id, r.body.size(), true);
  return true;
}

template <io::byte_stream Stream, io::timer_service Timers, class Storage>
bool client<Stream, Timers, Storage>::put_fields(client_response& r, const event& ev) noexcept {
  std::span<const http::field>& out = ev.trailers ? r.trailers : r.fields;
  if (r.arena == nullptr) { // no arena: only an empty list fits
    out = {};
    return ev.fields.empty();
  }
  return http::copy_fields(*r.arena, ev.fields, out);
}

template <io::byte_stream Stream, io::timer_service Timers, class Storage>
void client<Stream, Timers, Storage>::on_event(const event& ev,
                                               std::span<client_response> rs) noexcept {
  client_response* r = nullptr;
  for (auto& x : rs)
    if (x.stream == ev.stream && x.stream != 0 && x.result == outcome::pending)
      r = &x;
  switch (ev.kind) {
  case event_kind::headers:
    if (!r)
      return;
    if (ev.too_large) {
      r->result = outcome::too_large;
      c_.reset(ev.stream, error_code::cancel);
      return;
    }
    if (ev.interim) {
      ++stats_->interim;
      return;
    }
    if (!ev.trailers)
      r->status = ev.status;
    if (!put_fields(*r, ev)) {
      r->result = outcome::too_large;
      c_.reset(ev.stream, error_code::cancel);
      return;
    }
    if (ev.end_stream)
      complete(*r, rs);
    return;
  case event_kind::data:
    c_.consume(ev.stream, ev.data.size());
    if (!r)
      return;
    {
      const std::size_t room = r->body_storage.size() - r->body_size;
      const std::size_t n = ev.data.size() < room ? ev.data.size() : room;
      if (n)
        std::memcpy(r->body_storage.data() + r->body_size, ev.data.data(), n);
      r->body_size += n;
      if (n < ev.data.size())
        r->truncated = true;
    }
    if (ev.end_stream)
      complete(*r, rs);
    return;
  case event_kind::reset:
  case event_kind::stream_error:
    if (!r)
      return;
    ++stats_->resets;
    r->code = ev.code;
    r->result = ev.code == error_code::refused_stream ? outcome::refused : outcome::reset;
    return;
  case event_kind::goaway:
    // Streams above the server's last were not processed (the core closed them).
    for (auto& x : rs)
      if (x.result == outcome::pending && x.stream != 0 && !c_.find(x.stream)) {
        ++stats_->refused;
        x.result = outcome::refused;
        x.code = ev.code;
      }
    return;
  default:
    return;
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Storage>
vtr::task<bool> client<Stream, Timers, Storage>::exchange(std::span<const client_request> rq,
                                                          std::span<client_response> rs) {
  if (rs.size() < rq.size())
    co_return false;
  if (!cfg_->valid()) { // nothing is sent, not even the preface
    for (std::size_t i = 0; i < rq.size(); ++i)
      rs[i].result = outcome::failed;
    co_return false;
  }
  if (in_.empty() || out_.empty() || in_.capacity() < pcfg_.max_frame_size + frame_header_size)
    co_return false;
  std::size_t next = 0;
  bool held = false; // in_ holds frames that wait for owed answers to be flushed
  for (;;) {
    // Control frames first (the preface and SETTINGS precede every stream, 3.4).
    out_.commit(static_cast<std::uint32_t>(c_.write_control(out_.spare())));
    // New streams while the server's limit, our table and the output buffer allow.
    while (next < rq.size() && !c_.failed()) {
      if (c_.peer_going_away()) {
        ++stats_->refused;
        rs[next++].result = outcome::refused;
        continue;
      }
      if (!start(rq[next], rs[next]))
        break;
      ++next;
    }
    // Control frames, then request bodies by priority.
    out_.commit(static_cast<std::uint32_t>(c_.write_control(out_.spare())));
    for (;;) {
      const std::uint32_t id = c_.next_stream();
      if (id == 0)
        break;
      std::size_t i = 0;
      while (i < rq.size() && rs[i].stream != id)
        ++i;
      if (i == rq.size()) {
        c_.set_pending(id, 0, false);
        continue;
      }
      const auto rest = rq[i].body.subspan(rs[i].sent);
      const data_written w = c_.write_data(id, rest, true, out_.spare());
      if (w.written == 0)
        break;
      out_.commit(static_cast<std::uint32_t>(w.written));
      rs[i].sent += w.taken;
    }
    if (out_.size() > 0) {
      if (!co_await flush())
        break;
      continue;
    }
    bool done = next == rq.size();
    for (std::size_t i = 0; i < next; ++i)
      done = done && rs[i].result != outcome::pending;
    if (done)
      co_return true;
    if (c_.failed())
      break;
    // Responses: read under the timeout (unless frames already read wait), then every
    // complete frame.
    if (!held) {
      if (in_.size() == 0) {
        in_.clear();
      } else if (in_.headroom() > 0) {
        const std::uint32_t n = in_.size();
        std::memmove(in_.storage(), in_.bytes().data(), n);
        in_.set_region(0, n);
      }
      io::cancel_source src;
      typename Timers::deadline dl(*t_, src, t_->now() + cfg_->read_timeout);
      auto r = co_await s_->read(std::move(in_), src.token());
      in_ = std::move(r.buffer);
      if (!r.status || *r.status == 0) {
        if (!r.status && r.status.error() == io::error::canceled)
          ++stats_->timeouts;
        break;
      }
    }
    held = false;
    for (;;) {
      const receive_result e = c_.receive(in_.bytes());
      if (e.ev.kind != event_kind::none)
        on_event(e.ev, rs.first(next));
      in_.trim_front(static_cast<std::uint32_t>(e.consumed));
      if (e.control_due) {
        // Owed answers at a bound: written before the next frame, or flushed first (the
        // loop's top) when out_ is full.
        out_.commit(static_cast<std::uint32_t>(c_.write_control(out_.spare())));
        held = c_.control_due();
        if (held)
          break;
        continue;
      }
      if (e.ev.kind == event_kind::none || c_.failed())
        break;
    }
  }
  // The connection failed: whatever is not complete failed with it.
  out_.commit(static_cast<std::uint32_t>(c_.write_control(out_.spare())));
  (void)co_await flush();
  for (auto& x : rs.first(rq.size()))
    if (x.result == outcome::pending)
      x.result = outcome::failed;
  co_return false;
}

template <io::byte_stream Stream, io::timer_service Timers, class Storage>
vtr::task<bool> client<Stream, Timers, Storage>::flush() {
  if (out_.size() == 0)
    co_return true;
  io::cancel_source src;
  typename Timers::deadline dl(*t_, src, t_->now() + cfg_->write_timeout);
  auto c = co_await io::write_all(*s_, std::move(out_), src.token());
  out_ = std::move(c.buffer);
  out_.clear();
  co_return c.status.has_value();
}

template <io::byte_stream Stream, io::timer_service Timers, class Storage>
vtr::task<void> client<Stream, Timers, Storage>::close() {
  c_.shutdown();
  if (!out_.empty()) {
    out_.commit(static_cast<std::uint32_t>(c_.write_control(out_.spare())));
    (void)co_await flush();
  }
  (void)s_->shutdown_write();
  s_->close();
}

} // namespace vtr::http2
