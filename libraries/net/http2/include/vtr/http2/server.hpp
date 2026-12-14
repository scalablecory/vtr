// HTTP/2 server over any io::byte_stream and io::timer_service (decision 0048): cleartext
// with prior knowledge (RFC 9113 3.3), the client sending the preface first. TLS with ALPN
// comes with the TLS library.
//
// The handler is the buffered HTTP/1.1 one, `void operator()(const http::request&,
// http::response&)` (the same object can serve both protocols); it is called when a
// request's END_STREAM arrives, with the head rebuilt as an http::request_head (pseudo
// fields as method, target and host) and the whole body. The response it builds goes out
// as HEADERS (:status, then content-type, server, date, content-length, the prepared set,
// the added fields) and DATA under flow control; the responses of every open stream are
// interleaved by RFC 9218 priority. The handler gets an http2::response, an
// http::response that also takes a prepared HPACK set (http2::prepare).
//
// One coroutine per connection reads frames, calls handlers and writes; it reads only
// when nothing can be written (decision 0048), each read and write under a deadline.
// Memory: the connection storage (`Storage`, in the connection object), two buffers from
// `conn_pool` (input and output, each at least max_frame_size + 9 octets), one from
// `conn_pool` per request with a body (the body, up to limits.max_body), one from
// `resp_pool` per response until it is sent, and an arena per request from the arena
// source (`Arenas`, as http::connection's): the head (method, path, authority and fields,
// copied out of the decoded list when the HEADERS arrive) and the trailers live there,
// with what the handler allocates, until the stream ends unless the handler takes it.
#pragma once

#include <array>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>
#include <vtr/allocators/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>
#include <vtr/http2/connection.hpp>
#include <vtr/http2/prepared.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http2 {

struct server_config {
  config protocol{}; // its side is taken as server
  // max_body. A request's fields are bounded by the protocol's max_header_list_size and
  // the decoder's field table, not by max_head.
  http::limits limits{};
  time::duration idle_timeout = time::seconds(30);  // no stream open and nothing received
  time::duration read_timeout = time::seconds(30);  // streams open and nothing received
  time::duration write_timeout = time::seconds(30); // one write
  time::duration linger = time::seconds(1);         // draining input before close
  std::string_view server_name = "vtr";
  time::duration accept_backoff = time::milliseconds(100);
  // Requests with a body being received at once on one connection, each holding a
  // conn_pool buffer; more are refused (REFUSED_STREAM, retryable), so one client cannot
  // take the pool from the others by opening streams it never finishes.
  std::uint32_t max_request_buffers = 4;

  // Refuses a protocol config that is not valid, a timeout or accept backoff that is not
  // positive (a backoff of 0 would spin on a failing accept), a negative linger, and no
  // request buffers (every request with a body would be refused). serve() returns at once
  // and a server_connection closes its stream at once (counted in invalid_config) when the
  // config is not valid.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const time::duration zero{};
    return protocol.valid() && idle_timeout > zero && read_timeout > zero && write_timeout > zero &&
           linger >= zero && accept_backoff > zero && max_request_buffers > 0;
  }
};

struct server_stats {
  std::uint64_t connections = 0, requests = 0, responses = 0,
                no_buffer = 0, // connections closed for want of their two buffers
      refused_no_buffer = 0,   // streams refused: no request buffer, or max_request_buffers
      too_large = 0,           // answered 431 (fields over the limits, or the arena full)
      no_arena = 0,            // answered 503: the arena source had no arena
      body_too_large = 0,      // answered 413
      no_response_buffer = 0,  // answered 503 without a body
      oversized_heads = 0,     // responses whose fields did not fit or HTTP/2 cannot carry: 500
      invalid_status = 0,      // handler statuses outside 200-599: answered 500
      timeouts = 0, accept_errors = 0, rejected_connections = 0;
  std::uint64_t invalid_config = 0; // streams closed at once: server_config::valid() is false
  std::uint64_t active = 0;
  http2::stats protocol; // every connection's core counts here
};

// The response a handler builds: an http::response, which can also use a prepared HPACK
// set (prepared.hpp). The set's fields come before add_field's; its Server or
// Content-Type replace the connection's.
class response : public http::response {
public:
  explicit response(vtr::lease& buf) noexcept : http::response(buf) {}
  using http::response::use;
  bool use(prepared_view p) noexcept {
    if (p.use != http::prepared_for::response)
      return false;
    h2_ = p;
    if (p.status != 0)
      status = p.status;
    return true;
  }
  [[nodiscard]] std::span<const http::field> added() const noexcept {
    return {extra_, extra_count_};
  }
  [[nodiscard]] const http::prepared_view& h1_prepared() const noexcept { return prepared_; }
  [[nodiscard]] const prepared_view& h2_prepared() const noexcept { return h2_; }

private:
  prepared_view h2_{};
};

// The arena source of a server whose composition gives none: each request's arena a block
// from the default pool with room for a header list and a trailer list of
// max_header_list_size each (RFC 9113 6.5.2 counts 32 octets per field, an entry's size)
// and the limits' handler_room for the handler, given back when the stream ends.
struct default_arenas : alloc::block_arenas<alloc::default_pool> {
  static constexpr std::size_t arena_slack = 256; // the request_head, alignment padding
  explicit default_arenas(const server_config& cfg) noexcept
      : block_arenas(2 * std::size_t{cfg.protocol.max_header_list_size} + cfg.limits.handler_room +
                     arena_slack) {}
};

// One HTTP/2 connection's server (see the header comment). `Arenas` lends each request its
// arena (alloc::arena_source).
template <io::byte_stream Stream, io::timer_service Timers, class Handler,
          class Storage = connection_storage<>, alloc::arena_source Arenas = default_arenas>
class server_connection {
public:
  // A response's field block may take at most this many octets (more: 500).
  static constexpr std::size_t response_room = 4096;
  using held = http::held_arenas<Arenas, default_arenas>;

  // Every argument is referenced and must outlive the connection. Each request's arena
  // from a default_arenas of the connection's own.
  server_connection(Stream& stream, Timers& timers, buffer_pool& conn_pool, buffer_pool& resp_pool,
                    Handler& handler, const server_config& cfg, server_stats& stats) noexcept
    requires std::same_as<Arenas, default_arenas>
      : server_connection(stream, timers, conn_pool, resp_pool, handler, cfg, stats, held(cfg)) {}
  // Each request's arena from `arenas`.
  server_connection(Stream& stream, Timers& timers, buffer_pool& conn_pool, buffer_pool& resp_pool,
                    Handler& handler, const server_config& cfg, server_stats& stats,
                    Arenas& arenas) noexcept
      : server_connection(stream, timers, conn_pool, resp_pool, handler, cfg, stats, held(arenas)) {
  }
  // The source as held (detail::hold_arenas).
  server_connection(Stream& stream, Timers& timers, buffer_pool& conn_pool, buffer_pool& resp_pool,
                    Handler& handler, const server_config& cfg, server_stats& stats,
                    held arenas) noexcept
      : s_(&stream), t_(&timers), conn_pool_(&conn_pool), resp_pool_(&resp_pool), h_(&handler),
        cfg_(&cfg), stats_(&stats), pcfg_(cfg.protocol), arenas_(arenas) {
    pcfg_.side = role::server;
  }
  server_connection(const server_connection&) = delete;

  vtr::task<void> run(io::cancel_token stop);

private:
  enum class read_result : std::uint8_t { data, eof, timeout, failed };
  struct stream_ctx {
    std::uint32_t id = 0;
    alloc::owned_arena arena;           // the request's: its head, trailers, the handler's
    http::request_head* head = nullptr; // in `arena`, from the request's HEADERS
    vtr::lease req;                     // the request body, when it has one
    vtr::lease resp;                    // response body still to send
    http::retained fwd;                 // or a forwarded body
    std::size_t fwd_sent = 0;
    bool request_done = false; // END_STREAM received
    bool answered = false;     // a response went out (an error answer, the rest dropped)
  };

  stream_ctx* ctx(std::uint32_t id) noexcept {
    for (auto& c : ctx_)
      if (c.id == id)
        return &c;
    return nullptr;
  }
  stream_ctx* new_ctx(std::uint32_t id) noexcept {
    for (auto& c : ctx_)
      if (c.id == 0) {
        c = {};
        c.id = id;
        return &c;
      }
    return nullptr;
  }
  void release(std::uint32_t id) noexcept {
    if (stream_ctx* c = ctx(id))
      *c = {};
  }

  void on_event(const event& ev) noexcept;
  void on_request(const event& ev) noexcept;
  void on_data(const event& ev) noexcept;
  void on_trailers(const event& ev) noexcept;
  void complete(stream_ctx& sc) noexcept;
  void refuse(stream_ctx& sc, std::uint16_t status) noexcept;
  // Takes the request's arena and copies its head into it (c.head); the status to answer
  // with when it cannot (503: no arena, 431: the arena is full), else 0.
  std::uint16_t store_head(stream_ctx& c, const event& ev) noexcept;
  void call_handler(std::uint32_t id, std::span<const std::byte> body, stream_ctx* c) noexcept;
  void answer(std::uint32_t id, std::uint16_t status, stream_ctx* c, bool head_request = false,
              response* rs = nullptr, vtr::lease* body = nullptr) noexcept;
  void response_done(stream_ctx& c) noexcept;
  void fill_output() noexcept;
  static bool needs_room(const event& ev) noexcept {
    return (ev.kind == event_kind::headers || ev.kind == event_kind::data) && ev.end_stream;
  }
  vtr::task<bool> flush();
  vtr::task<read_result> read_more(io::cancel_token stop, bool stopping);
  vtr::task<void> finish(bool goaway);

  Stream* s_;
  Timers* t_;
  buffer_pool* conn_pool_;
  buffer_pool* resp_pool_;
  Handler* h_;
  const server_config* cfg_;
  server_stats* stats_;
  config pcfg_;
  held arenas_; // lends each request its arena
  Storage storage_{};
  connection* c_ = nullptr;
  vtr::lease in_, out_;
  std::array<stream_ctx, Storage::max_streams> ctx_{};
};

// --- the connection loop --------------------------------------------------------------------

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
vtr::task<void>
server_connection<Stream, Timers, Handler, Storage, Arenas>::run(io::cancel_token stop) {
  ++stats_->connections;
  if (!cfg_->valid()) {
    ++stats_->invalid_config;
    s_->close();
    co_return;
  }
  in_ = conn_pool_->try_acquire();
  out_ = conn_pool_->try_acquire();
  if (in_.empty() || out_.empty() || in_.capacity() < pcfg_.max_frame_size + frame_header_size ||
      out_.capacity() < response_room + 64) {
    ++stats_->no_buffer;
    s_->close();
    co_return;
  }
  connection c(pcfg_, storage_.view(), stats_->protocol);
  c_ = &c;
  bool stopping = false, goaway = true;
  for (;;) {
    // Every complete frame already received.
    bool broken = false;
    for (;;) {
      const receive_result r = c.receive(in_.bytes());
      if (r.ev.kind == event_kind::none) {
        in_.trim_front(static_cast<std::uint32_t>(r.consumed));
        break;
      }
      // A handler's response head is written as soon as it returns (its fields are
      // borrowed until then): make room first. DATA borrowed from in_ stays valid.
      if (needs_room(r.ev) && out_.tailroom() < response_room + 64 && !co_await flush()) {
        broken = true;
        break;
      }
      on_event(r.ev);
      in_.trim_front(static_cast<std::uint32_t>(r.consumed));
      if (c.failed())
        break;
    }
    if (broken)
      break;
    fill_output();
    if (out_.size() > 0) {
      if (!co_await flush())
        break;
      continue; // windows or room may allow more now
    }
    if (c.failed()) {
      goaway = false; // already written
      break;
    }
    if (stop.requested() && !stopping) {
      stopping = true;
      c.shutdown(); // GOAWAY: no new streams; the open ones finish
      continue;
    }
    if (c.going_away() && c.active_streams() == 0) {
      goaway = false;
      break;
    }
    if (c.peer_going_away() && c.active_streams() == 0)
      break; // the client opens no more streams: our GOAWAY, then close

    const read_result rr = co_await read_more(stop, stopping);
    if (rr == read_result::data)
      continue;
    if (rr == read_result::timeout)
      ++stats_->timeouts;
    goaway = rr != read_result::eof && rr != read_result::failed;
    break;
  }
  co_await finish(goaway && !c.failed());
  for (auto& x : ctx_)
    x = {};
  c_ = nullptr;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::on_event(
    const event& ev) noexcept {
  switch (ev.kind) {
  case event_kind::headers:
    if (ev.trailers)
      on_trailers(ev);
    else
      on_request(ev);
    break;
  case event_kind::data:
    on_data(ev);
    break;
  case event_kind::reset:
  case event_kind::stream_error:
    release(ev.stream);
    break;
  default:
    break;
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::on_request(
    const event& ev) noexcept {
  ++stats_->requests;
  stream_ctx* c = new_ctx(ev.stream);
  if (!c) { // cannot happen: one context per core slot
    c_->reset(ev.stream, error_code::internal_error);
    return;
  }
  c->request_done = ev.end_stream;
  if (ev.too_large || ev.fields.size() > UINT16_MAX) {
    ++stats_->too_large;
    refuse(*c, 431);
    return;
  }
  if (const std::uint16_t status = store_head(*c, ev); status != 0) {
    refuse(*c, status);
    return;
  }
  if (ev.end_stream) { // no body
    call_handler(ev.stream, {}, c);
    return;
  }
  std::uint32_t buffered = 0;
  for (const auto& x : ctx_)
    buffered += x.req.empty() ? 0 : 1;
  if (buffered < cfg_->max_request_buffers)
    c->req = conn_pool_->try_acquire();
  if (c->req.empty()) {
    ++stats_->refused_no_buffer;
    release(ev.stream);
    c_->reset(ev.stream, error_code::refused_stream); // the client may retry it
  }
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
std::uint16_t
server_connection<Stream, Timers, Handler, Storage, Arenas>::store_head(stream_ctx& c,
                                                                        const event& ev) noexcept {
  static_assert(std::is_trivially_destructible_v<http::request_head>); // never destroyed
  c.arena = alloc::owned_arena(arenas_.get(), arenas_.get().acquire());
  if (!c.arena) {
    ++stats_->no_arena;
    return 503;
  }
  const alloc::arena_ref arena(c.arena);
  void* at = arena.allocate(sizeof(http::request_head), alignof(http::request_head));
  const auto copy = [&](std::string_view s) {
    const std::span<char> out = http::copy_into(arena, {s.data(), s.size()});
    return std::string_view(out.data(), out.size());
  };
  std::span<const http::field> fields;
  if (at == nullptr || !http::copy_fields(arena, ev.fields, fields)) {
    ++stats_->too_large;
    return 431;
  }
  auto* head = ::new (at) http::request_head;
  head->method = copy(ev.method);
  head->target = copy(ev.path);
  head->host = copy(ev.authority);
  if (head->method.size() != ev.method.size() || head->target.size() != ev.path.size() ||
      head->host.size() != ev.authority.size()) {
    ++stats_->too_large;
    return 431;
  }
  head->fields = fields.data();
  head->field_count = static_cast<std::uint16_t>(fields.size()); // at most UINT16_MAX
  c.head = head;
  return 0;
}

// Answers `status` without calling the handler; the request's arena and body go back now
// (the rest of the request, if it is still arriving, is discarded).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::refuse(
    stream_ctx& sc, std::uint16_t status) noexcept {
  sc.head = nullptr;
  sc.arena.release();
  sc.req.reset();
  answer(sc.id, status, &sc);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::on_data(
    const event& ev) noexcept {
  c_->consume(ev.stream, ev.data.size());
  stream_ctx* c = ctx(ev.stream);
  if (!c || c->answered || c->req.empty())
    return; // answered early (413, 431): the rest is discarded
  if (ev.data.size() > c->req.tailroom() ||
      c->req.size() + ev.data.size() > cfg_->limits.max_body) {
    ++stats_->body_too_large;
    c->request_done = ev.end_stream;
    refuse(*c, 413);
    return;
  }
  if (!ev.data.empty())
    std::memcpy(c->req.append(static_cast<std::uint32_t>(ev.data.size())).data(), ev.data.data(),
                ev.data.size());
  if (!ev.end_stream)
    return;
  c->request_done = true;
  complete(*c); // no trailers
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::on_trailers(
    const event& ev) noexcept {
  stream_ctx* c = ctx(ev.stream);
  if (!c || c->answered || c->req.empty())
    return;
  c->request_done = true;
  std::span<const http::field> trailers;
  if (ev.too_large || ev.fields.size() > UINT16_MAX ||
      !http::copy_fields(c->arena, ev.fields, trailers)) {
    ++stats_->too_large;
    refuse(*c, 431);
    return;
  }
  c->head->trailer_fields = trailers.data();
  c->head->trailer_count = static_cast<std::uint16_t>(trailers.size());
  complete(*c);
}

// The request's END_STREAM after a body: the handler is called with the head from the
// request's arena and the body from its buffer.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::complete(
    stream_ctx& sc) noexcept {
  const auto body = sc.req.bytes();
  sc.head->body = http::framing::length;
  sc.head->content_length = body.size();
  // The request buffer is kept until the handler returns (the body points into it).
  vtr::lease keep = std::move(sc.req);
  call_handler(sc.id, body, &sc);
  keep.reset();
}

// Calls the handler and answers with its response; the request's arena goes back after
// that, unless the handler took it (http::request::take_arena).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::call_handler(
    std::uint32_t id, std::span<const std::byte> body, stream_ctx* c) noexcept {
  vtr::lease rb = resp_pool_->try_acquire();
  if (rb.empty()) {
    ++stats_->no_response_buffer;
    refuse(*c, 503);
    return;
  }
  response rs(rb);
  const http::request_head& head = *c->head;
  const http::request rq(head, body, nullptr, &c->arena);
  (*h_)(rq, rs); // an http::response& parameter binds to it; a generic one sees response
  if (!rs.valid_status()) {
    ++stats_->invalid_status;
    refuse(*c, 500);
    return;
  }
  // The response's fields may be in the arena: it goes back once they are written.
  answer(id, rs.status, c, head.method == "HEAD", &rs, &rb);
  c->head = nullptr;
  c->arena.release();
}

// Writes a response's HEADERS and, when it has content, queues its body. Without `rs` it
// is an error answer: no content.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::answer(
    std::uint32_t id, std::uint16_t status, stream_ctx* c, bool head_request, response* rs,
    vtr::lease* body) noexcept {
  c->answered = true;
  http::retained fwd;
  std::span<const std::byte> content;
  bool no_content = status < 200 || status == 204 || status == 304;
  if (rs) {
    fwd = rs->take_forwarded();
    content = fwd ? fwd.bytes() : body->bytes();
  }
  char digits[3] = {static_cast<char>('0' + status / 100),
                    static_cast<char>('0' + status / 10 % 10),
                    static_cast<char>('0' + status % 10)};
  char length[20];
  std::size_t length_size = 0;
  {
    std::uint64_t v = content.size();
    char d[20];
    do
      d[length_size++] = static_cast<char>('0' + v % 10);
    while (v /= 10);
    for (std::size_t i = 0; i < length_size; ++i)
      length[i] = d[length_size - 1 - i];
  }
  // Fields: content-type, server, date, content-length, an HTTP/1.1 prepared set's lines,
  // the added ones. (An HPACK prepared set goes as it is.)
  http::field f[64];
  std::size_t n = 0;
  const http::field status_field{":status", std::string_view(digits, 3)};
  std::span<const http::field> pseudo(&status_field, 1);
  std::span<const std::byte> prepared;
  std::uint8_t has = 0;
  bool overflow = false;
  if (rs) {
    const prepared_view& h2p = rs->h2_prepared();
    const http::prepared_view& h1p = rs->h1_prepared();
    if (!h2p.empty()) {
      has = h2p.flags;
      prepared = h2p.image;
      if (h2p.status != 0) {
        if (h2p.status == status)
          pseudo = {};
        else
          prepared = prepared.subspan(h2p.status_bytes);
      }
    } else if (!h1p.empty()) {
      has = h1p.flags;
      std::string_view lines = h1p.image;
      if (h1p.status != 0)
        lines = lines.substr(lines.find("\r\n") + 2); // the status line
      while (!lines.empty()) {
        const std::size_t end = lines.find("\r\n");
        const std::string_view line = lines.substr(0, end);
        lines = end == std::string_view::npos ? std::string_view{} : lines.substr(end + 2);
        const std::size_t colon = line.find(':');
        if (n == 32 || colon == std::string_view::npos) {
          overflow = true;
          break;
        }
        std::string_view v = line.substr(colon + 1);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
          v.remove_prefix(1);
        f[n++] = {line.substr(0, colon), v};
      }
    }
  }
  const std::size_t prepared_fields = n;
  (void)prepared_fields;
  if (!no_content && rs && !(has & http::has_content_type))
    f[n++] = {"content-type", rs->content_type};
  if (!(has & http::has_server) && !cfg_->server_name.empty())
    f[n++] = {"server", cfg_->server_name};
  char date[29];
  if constexpr (requires(Handler& h) {
                  { h.unix_time() } -> std::convertible_to<std::int64_t>;
                }) {
    http::format_http_date(h_->unix_time(), date);
    f[n++] = {"date", std::string_view(date, 29)};
  }
  if (!no_content)
    f[n++] = {"content-length", std::string_view(length, length_size)};
  if (rs)
    for (const auto& x : rs->added()) {
      if (n == 64) {
        overflow = true;
        break;
      }
      f[n++] = x;
    }
  header_list hl{pseudo, prepared, {f, n}};
  if (overflow || c_->headers_bound(hl) > response_room) {
    ++stats_->oversized_heads;
    answer(id, 500, c);
    return;
  }
  const bool end = no_content || content.empty() || head_request;
  auto w = c_->write_headers(id, hl, end, out_.spare());
  if (!w) {
    if (w.error() == send_error::invalid_field && rs) {
      // A field HTTP/2 cannot carry (a connection-specific one, a value with surrounding
      // whitespace): answered 500 instead, without the handler's fields.
      ++stats_->oversized_heads;
      answer(id, 500, c);
      return;
    }
    c_->reset(id, error_code::internal_error);
    release(id);
    return;
  }
  out_.commit(static_cast<std::uint32_t>(*w));
  ++stats_->responses;
  if (end) {
    response_done(*c);
    return;
  }
  if (fwd) {
    c->fwd = std::move(fwd);
  } else {
    c->resp = std::move(*body);
  }
  c_->set_pending(id, content.size(), true);
}

// The response ended: a request still sending is told to stop (RFC 9113 8.1).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::response_done(
    stream_ctx& c) noexcept {
  const std::uint32_t id = c.id;
  if (!c.request_done && c_->find(id))
    c_->reset(id, error_code::no_error);
  release(id);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
void server_connection<Stream, Timers, Handler, Storage, Arenas>::fill_output() noexcept {
  out_.commit(static_cast<std::uint32_t>(c_->write_control(out_.spare())));
  for (;;) {
    const std::uint32_t id = c_->next_stream();
    if (id == 0)
      break;
    stream_ctx* c = ctx(id);
    if (!c) {
      c_->set_pending(id, 0, false);
      continue;
    }
    std::span<const std::byte> rest =
        c->fwd ? c->fwd.bytes().subspan(c->fwd_sent) : std::span<const std::byte>(c->resp.bytes());
    const data_written w = c_->write_data(id, rest, true, out_.spare());
    if (w.written == 0)
      break;
    out_.commit(static_cast<std::uint32_t>(w.written));
    if (c->fwd)
      c->fwd_sent += w.taken;
    else
      c->resp.trim_front(static_cast<std::uint32_t>(w.taken));
    if (w.ended)
      response_done(*c);
  }
  out_.commit(static_cast<std::uint32_t>(c_->write_control(out_.spare())));
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
vtr::task<bool> server_connection<Stream, Timers, Handler, Storage, Arenas>::flush() {
  if (out_.size() == 0)
    co_return true;
  io::cancel_source src;
  typename Timers::deadline dl(*t_, src, t_->now() + cfg_->write_timeout);
  auto c = co_await io::write_all(*s_, std::move(out_), src.token());
  out_ = std::move(c.buffer);
  out_.clear();
  co_return c.status.has_value();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
auto server_connection<Stream, Timers, Handler, Storage, Arenas>::read_more(io::cancel_token stop,
                                                                            bool stopping)
    -> vtr::task<read_result> {
  // The unread bytes move to the front, so a whole frame always fits.
  if (in_.size() == 0) {
    in_.clear();
  } else if (in_.headroom() > 0) {
    const std::uint32_t n = in_.size();
    std::memmove(in_.storage(), in_.bytes().data(), n);
    in_.set_region(0, n);
  }
  // Once stopping, `stop` no longer cancels reads (it already has been requested).
  io::linked_cancel_source src(stopping ? io::cancel_token{} : stop);
  const time::duration limit = c_->active_streams() == 0 ? cfg_->idle_timeout : cfg_->read_timeout;
  typename Timers::deadline dl(*t_, src.source(), t_->now() + limit);
  auto r = co_await s_->read(std::move(in_), src.token());
  in_ = std::move(r.buffer);
  if (!r.status) {
    if (r.status.error() == io::error::canceled)
      co_return stop.requested() && !stopping ? read_result::data : read_result::timeout;
    co_return read_result::failed;
  }
  co_return *r.status == 0 ? read_result::eof : read_result::data;
}

// GOAWAY (when the connection is still sound and has not sent one), then a graceful close:
// shut down writing, drain input briefly, close.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Storage,
          alloc::arena_source Arenas>
vtr::task<void> server_connection<Stream, Timers, Handler, Storage, Arenas>::finish(bool goaway) {
  if (goaway)
    c_->shutdown();
  if (!out_.empty()) {
    out_.commit(static_cast<std::uint32_t>(c_->write_control(out_.spare())));
    (void)co_await flush();
  }
  if (s_->shutdown_write() && !in_.empty()) {
    io::cancel_source src;
    typename Timers::deadline dl(*t_, src, t_->now() + cfg_->linger);
    while (!src.token().requested()) {
      in_.clear();
      auto r = co_await s_->read(std::move(in_), src.token());
      in_ = std::move(r.buffer);
      if (!r.status || *r.status == 0 || in_.empty())
        break;
    }
  }
  s_->close();
}

namespace detail {
// The holder of `arenas`, or of a default_arenas sized from `cfg` when it is null (only
// for default_arenas).
template <class Arenas>
http::held_arenas<Arenas, default_arenas>
hold_arenas(Arenas* arenas, [[maybe_unused]] const server_config& cfg) noexcept {
  using held = http::held_arenas<Arenas, default_arenas>;
  if constexpr (std::same_as<Arenas, default_arenas>)
    return arenas ? held(*arenas) : held(cfg);
  else
    return held(*arenas);
}

// Serves a stream already counted in stats.active, and uncounts it at the end.
template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler,
          alloc::arena_source Arenas>
vtr::task<void> serve_counted(Stream stream, Timers& timers, buffer_pool& conn_pool,
                              buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                              server_stats& stats, io::cancel_token stop, Arenas* arenas) {
  {
    server_connection<Stream, Timers, Handler, Storage, Arenas> c(
        stream, timers, conn_pool, resp_pool, handler, cfg, stats, hold_arenas(arenas, cfg));
    co_await c.run(stop);
  }
  --stats.active;
}

// serve(), with every connection's arenas from `arenas`, or from a default_arenas of its
// own when that is null (only for default_arenas).
template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner, alloc::arena_source Arenas>
vtr::task<void> serve_with(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                           buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                           server_stats& stats, unsigned max_connections, io::cancel_token stop,
                           Arenas* arenas) {
  if (!cfg.valid()) // nothing accepted: every connection would be closed at once
    co_return;
  while (!stop.requested()) {
    auto s = co_await listener.accept(stop);
    if (!s) {
      const auto action = io::after_failed_accept(s.error());
      if (action == io::accept_action::stop)
        co_return;
      ++stats.accept_errors;
      if (action == io::accept_action::back_off)
        co_await io::pause_until(timers, timers.now() + cfg.accept_backoff, stop);
      continue;
    }
    if (stats.active >= max_connections) {
      ++stats.rejected_connections;
      s->close();
      continue;
    }
    if constexpr (requires { s->set_nodelay(true); })
      s->set_nodelay(true);
    ++stats.active;
    sp.spawn(serve_counted<Storage>(std::move(*s), timers, conn_pool, resp_pool, handler, cfg,
                                    stats, stop, arenas));
  }
}
} // namespace detail

// Serves one accepted stream to completion, each request's arena from `arenas` (which must
// outlive the connection), or from a default_arenas of the connection's own when not given.
template <class Storage = connection_storage<>, io::byte_stream Stream, io::timer_service Timers,
          class Handler, alloc::arena_source Arenas>
vtr::task<void> serve_connection(Stream stream, Timers& timers, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop, Arenas& arenas) {
  ++stats.active;
  return detail::serve_counted<Storage>(std::move(stream), timers, conn_pool, resp_pool, handler,
                                        cfg, stats, stop, &arenas);
}
template <class Storage = connection_storage<>, io::byte_stream Stream, io::timer_service Timers,
          class Handler>
vtr::task<void> serve_connection(Stream s, Timers& t, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop) {
  ++stats.active;
  return detail::serve_counted<Storage>(std::move(s), t, conn_pool, resp_pool, h, cfg, stats, stop,
                                        static_cast<default_arenas*>(nullptr));
}

// Accept loop (as http::serve): at most `max_connections` at once, a further one closed at
// once (counted); a failed accept is retried, backed off or ends the loop, never spun. Each
// request's arena comes from `arenas`, which must outlive every connection, or from a
// default_arenas of each connection's own when not given.
template <class Storage = connection_storage<>, io::stream_listener Listener,
          io::timer_service Timers, class Handler, http::spawner Spawner,
          alloc::arena_source Arenas>
vtr::task<void> serve(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      Arenas& arenas) {
  return detail::serve_with<Storage>(listener, timers, sp, conn_pool, resp_pool, handler, cfg,
                                     stats, max_connections, stop, &arenas);
}
template <class Storage = connection_storage<>, io::stream_listener Listener,
          io::timer_service Timers, class Handler, http::spawner Spawner>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop) {
  return detail::serve_with<Storage>(l, t, sp, conn_pool, resp_pool, h, cfg, stats, max_connections,
                                     stop, static_cast<default_arenas*>(nullptr));
}

} // namespace vtr::http2
