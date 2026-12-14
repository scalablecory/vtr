// HTTP/1.1 server connection handling, generic over any io::byte_stream (the transport
// adapter concept: simulated streams, io_uring TCP, native TCP) and any io::timer_service.
// It depends on no executor, transport or platform.
//
// One connection: read the head into the connection buffer (absolute deadline, so a slow
// sender cannot extend it), validate it, read the body (Content-Length or chunked, also
// under a deadline), call the handler, write the response, and keep the connection for the
// next request (pipelined bytes stay buffered) unless either side asked to close. Errors
// answer with the parser's status and close. Closing is graceful: shut down writing, drain
// input briefly, then close, so the response is not lost to a reset.
//
// Two kinds of handler, chosen at compile time (only the chosen path is instantiated):
//   - buffered: `void operator()(const request&, response&)`. The whole body is in the
//     connection buffer (its capacity bounds head plus body) and the response is built in
//     one response buffer. The handler may detach the request buffer against a retention
//     budget and forward it as the response body without a copy.
//   - streaming: `task<void> stream(const request_head&, auto& body, auto& out)`. The body
//     is pulled piece by piece (`co_await body.read()`), so it need not fit the buffer and
//     a handler that stops reading stops the sender (TCP flow control does the rest); the
//     response is written in pieces, chunked when its length is not declared, each write
//     awaiting the transport.
// A handler with a `std::int64_t unix_time()` member (seconds since 1970, from a wall
// clock) gets a Date field on every response (RFC 9110 6.6.1); without one, Date is
// omitted, as the RFC requires of a server without a clock.
//
// The connection's parts are defined in detail headers included at the end: the request
// head and the buffered and streamed requests (detail/server_head.hpp), the streaming
// request body (detail/server_body.hpp), and the response, its sends and the graceful
// close (detail/server_response.hpp).
#pragma once

#include <concepts>
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/detail/head_entries.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/prepared.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http {

struct server_config {
  http::limits limits{};
  time::duration idle_timeout = time::seconds(30);  // waiting for a request's first byte
  time::duration head_timeout = time::seconds(10);  // first byte to end of head
  time::duration body_timeout = time::seconds(30);  // end of head to end of body
  time::duration write_timeout = time::seconds(30); // one response (one write when streaming)
  time::duration linger = time::seconds(1);         // draining input before close
  std::uint32_t max_requests_per_connection = 1000;
  std::string_view server_name = "vtr";
  // After an accept that failed for want of a resource (descriptors, slots, buffers), the
  // accept loop waits this long before trying again: a failure is not a reason to spin.
  time::duration accept_backoff = time::milliseconds(100);
  // A connection over max_connections gets a 503 before it is closed. The write is done
  // by the accept loop itself, so it is bounded by this (it normally completes at once:
  // a new connection's send buffer is empty).
  time::duration reject_timeout = time::milliseconds(100);
  // Rejected connections that may close gracefully at once, each in a task of its own
  // (one frame from serve's `frames` and one timer): it writes the 503, shuts down writing
  // and discards input for up to `reject_timeout` + `linger`, so a request already received
  // does not turn the close into a reset (RFC 9293 3.10.4) that the client may see
  // instead of the 503. With 0, or while that many linger, the accept loop writes the
  // 503 itself and closes at once (the hazard in the README). Size `frames` and the
  // timer heap for max_connections + this.
  unsigned lingering_rejections = 0;

  // Refuses limits with no head budget; a timeout, the accept backoff (0 would spin on a
  // failing accept) or the reject timeout that is not positive; a negative linger; no
  // requests per connection; a server name that is not a valid field value (CR, LF or NUL
  // would inject a field). serve() returns at once, and a connection closes its stream at
  // once (counted in invalid_config), when the config is not valid.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const time::duration zero{};
    return limits.max_head > 0 && idle_timeout > zero && head_timeout > zero &&
           body_timeout > zero && write_timeout > zero && linger >= zero &&
           max_requests_per_connection > 0 && detail::prepared_value_ok(server_name) &&
           accept_backoff > zero && reject_timeout > zero;
  }
};

// Bytes of connection buffers that handlers may keep past the handler call, shared by all
// the connections the owner points at it. A detached buffer is charged its full capacity
// (what it keeps from the pool), not its body size, and refunded when released.
struct retention_budget {
  explicit retention_budget(std::uint64_t limit_bytes) noexcept : limit(limit_bytes) {}
  std::uint64_t limit;
  std::uint64_t used = 0, peak = 0, refused = 0, detached = 0;
};

// A request buffer taken out of its connection: owns the lease, and the budget charge
// until destroyed. bytes() is the body; the head the handler saw is in the same storage.
class retained {
public:
  retained() noexcept = default;
  retained(retained&& o) noexcept
      : l_(std::move(o.l_)), b_(std::exchange(o.b_, nullptr)), charged_(o.charged_) {}
  retained& operator=(retained&& o) noexcept {
    if (this != &o) {
      release();
      l_ = std::move(o.l_);
      b_ = std::exchange(o.b_, nullptr);
      charged_ = o.charged_;
    }
    return *this;
  }
  retained(const retained&) = delete;
  retained& operator=(const retained&) = delete;
  ~retained() { release(); }

  explicit operator bool() const noexcept { return !l_.empty(); }
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept { return l_.bytes(); }
  [[nodiscard]] std::size_t size() const noexcept { return l_.size(); }
  void release() noexcept {
    l_.reset();
    if (b_)
      b_->used -= charged_;
    b_ = nullptr;
  }

private:
  template <io::byte_stream, io::timer_service, class, class>
  friend class connection;
  friend class request;
  vtr::lease l_;
  retention_budget* b_ = nullptr;
  std::uint32_t charged_ = 0;
};

namespace detail {
// What a request needs to give its buffer away (filled by the connection).
struct detach_state {
  vtr::lease* in;
  buffer_pool* pool;
  std::size_t body_from, body_size, consumed;
  bool detached = false;
};
} // namespace detail

// The request as a buffered handler sees it: the head and the complete body, both borrowed
// from the connection buffer for the duration of the handler call. Copy what must outlive
// it, or detach().
class request {
public:
  request(const request_head& h, std::span<const std::byte> b,
          detail::detach_state* d = nullptr) noexcept
      : head(h), body(b), d_(d) {}
  const request_head& head;
  std::span<const std::byte> body;
  [[nodiscard]] std::string_view method() const noexcept { return head.method; }
  [[nodiscard]] std::string_view target() const noexcept { return head.target; }
  // Path without query.
  [[nodiscard]] std::string_view path() const noexcept {
    return head.target.substr(0, head.target.find('?'));
  }
  // Trailer fields of a chunked body (empty otherwise).
  [[nodiscard]] std::span<const field> trailers() const noexcept { return head.trailers(); }

  // Takes the connection buffer, with the body as its active region, so the body (and the
  // head, in the same storage) outlives the call without a copy. Charged to `budget`; the
  // connection continues with a fresh buffer from its pool. Empty (and `budget.refused`
  // counted) when the budget or the pool cannot cover it, or when already detached.
  [[nodiscard]] retained detach(retention_budget& budget) const noexcept {
    retained r;
    if (!d_ || d_->detached) {
      ++budget.refused;
      return r;
    }
    const std::uint32_t cap = d_->in->capacity();
    if (budget.limit - budget.used < cap) {
      ++budget.refused;
      return r;
    }
    vtr::lease fresh = d_->pool->try_acquire();
    const std::size_t rest = d_->in->size() - d_->consumed;
    if (fresh.empty() || fresh.tailroom() < rest) {
      ++budget.refused;
      return r;
    }
    if (rest)
      std::memcpy(fresh.append(static_cast<std::uint32_t>(rest)).data(),
                  d_->in->bytes().data() + d_->consumed, rest);
    r.l_ = std::move(*d_->in);
    r.l_.set_region(static_cast<std::uint32_t>(r.l_.offset() + d_->body_from),
                    static_cast<std::uint32_t>(d_->body_size));
    *d_->in = std::move(fresh);
    d_->detached = true;
    r.b_ = &budget;
    r.charged_ = cap;
    budget.used += cap;
    if (budget.used > budget.peak)
      budget.peak = budget.used;
    ++budget.detached;
    return r;
  }

private:
  detail::detach_state* d_;
};

// Status, content type and extra fields of a response, shared by both handler kinds.
class response_fields {
public:
  static constexpr unsigned max_extra = 8;
  std::uint16_t status = 200;
  // 1xx, 204 and 304 responses have no content, and no Content-Length or Transfer-Encoding
  // (RFC 9110 6.4.1, 8.6; RFC 9112 6.1): whatever the handler writes is dropped.
  [[nodiscard]] bool without_content() const noexcept {
    return status < 200 || status == 204 || status == 304;
  }
  // 205 has no content either, but RFC 9112 6.3 frames it as usual: Content-Length: 0.
  [[nodiscard]] bool empty_content() const noexcept { return without_content() || status == 205; }
  // A final status is 200 to 599: RFC 9110 15 has no code outside 100 to 599, a 1xx is
  // interim (15.2: a client sent one as the only response takes the next response on the
  // connection as this request's), and 101 needs an upgrade the server does not
  // implement. Any other is never sent: the connection answers 500 instead (if nothing
  // went out yet) and closes.
  [[nodiscard]] bool valid_status() const noexcept { return status >= 200 && status <= 599; }
  std::string_view content_type = "text/plain; charset=utf-8";
  bool close = false; // ask to close the connection after this response

  // Adds a field; name and value must stay valid until the response head is written and
  // must not contain CR, LF or NUL (fields failing that are refused). The fields the
  // connection writes itself (Content-Length, Transfer-Encoding, Connection, Date) are
  // refused, as prepared sets refuse them: a second framing field would let a downstream
  // recipient read the body differently (response splitting).
  bool add_field(std::string_view name, std::string_view value) noexcept {
    if (extra_count_ == max_extra || !valid_field(name, value) ||
        detail::owned_by_connection(name, prepared_for::response, 0))
      return false;
    extra_[extra_count_++] = {name, value};
    return true;
  }
  // Drops the fields add_field added (for a handler that gives up on a response before
  // its head went out, and answers with an error instead).
  void clear_fields() noexcept { extra_count_ = 0; }

  // Uses a prepared set (prepared.hpp, decision 0028): its lines go into the head as they
  // are, without being checked again; add_field's fields follow them. A prepared response
  // also sets `status` (changed afterwards, the status line is written anew and the
  // set's fields kept). A set holding Server or Content-Type replaces the connection's.
  // The image is borrowed until the head is written. False (and nothing changed) for a
  // set prepared for requests.
  bool use(prepared_view p) noexcept {
    if (p.use != prepared_for::response)
      return false;
    prepared_ = p;
    if (p.status != 0)
      status = p.status;
    return true;
  }

protected:
  static bool valid_field(std::string_view name, std::string_view value) noexcept {
    if (name.empty())
      return false;
    for (char c : name)
      if (!is_tchar(c))
        return false;
    for (char c : value)
      if (c == '\r' || c == '\n' || c == '\0')
        return false;
    return true;
  }
  template <io::byte_stream, io::timer_service, class, class>
  friend class connection;
  field extra_[max_extra]{};
  unsigned extra_count_ = 0;
  prepared_view prepared_{};
};

// A buffered response: a body written into the response buffer, or forwarded.
class response : public response_fields {
public:
  static constexpr std::uint32_t header_room = 512;

  explicit response(vtr::lease& buf) noexcept : buf_(&buf) {}

  // Appends body bytes; false (and nothing appended) when the buffer is full or the body
  // was forwarded.
  bool write(std::string_view s) noexcept {
    if (forwarded_ || s.size() > buf_->tailroom())
      return false;
    std::memcpy(buf_->append(static_cast<std::uint32_t>(s.size())).data(), s.data(), s.size());
    return true;
  }
  // Appends an unsigned decimal.
  bool write_number(std::uint64_t v) noexcept {
    char d[20];
    int n = 0;
    do
      d[n++] = static_cast<char>('0' + v % 10);
    while (v /= 10);
    char out[20];
    for (int i = 0; i < n; ++i)
      out[i] = d[n - 1 - i];
    return write({out, static_cast<std::size_t>(n)});
  }
  // Sends a retained buffer as the whole body, without copying it (anything written
  // before is discarded). The budget is refunded once it has been sent.
  void forward(retained r) noexcept {
    buf_->clear(buf_->headroom());
    forwarded_ = std::move(r);
  }
  [[nodiscard]] std::size_t body_size() const noexcept {
    return forwarded_ ? forwarded_.size() : buf_->size();
  }
  // For another protocol's connection (HTTP/2): the forwarded body, taken out to be sent
  // after the handler returns (empty when the body was written into the buffer).
  retained take_forwarded() noexcept { return std::move(forwarded_); }

private:
  template <io::byte_stream, io::timer_service, class, class>
  friend class connection;
  vtr::lease* buf_;
  retained forwarded_;
};

template <class H>
concept handler = requires(H& h, const request& rq, response& rs) { h(rq, rs); };

struct server_stats {
  std::uint64_t connections = 0, requests = 0, bad_requests = 0, timeouts = 0,
                rejected_connections = 0, pipelined = 0, streamed = 0,
                oversized_heads = 0, // responses whose head did not fit: answered with 500
      no_buffer = 0,                 // connections with no connection buffer: answered with 503
      accept_errors = 0,             // accepts that failed (not by stop or a peer's abort)
      invalid_status = 0, // handler statuses outside 200 to 599: answered with 500, closed
      batched = 0;        // responses held to leave with the next one (decision 0052)
  std::uint64_t invalid_config = 0; // connections closed at once: server_config::valid() false
  std::uint64_t active = 0;         // connections being served now
  std::uint64_t rejecting = 0;      // rejected connections closing gracefully now
};

// `Frames` is where the connection's coroutine frames come from (its own, not a streaming
// handler's): any allocator of the family (decision 0040), the default pool by default. A
// stateful one is referenced and must outlive the connection; a frame_pool_set sized for
// the connections makes them bounded and O(1) (see the README for frames per request).
template <io::byte_stream Stream, io::timer_service Timers, class Handler,
          class Frames = vtr::alloc::default_pool>
class connection {
  static_assert(vtr::frame_allocator_source<Frames>);
  // How a response body is delimited.
  enum class body_kind : std::uint8_t { length, chunked, until_close };

public:
  // `conn_pool` buffers hold one request head plus (buffered) body; `resp_pool` buffers
  // hold one response (buffered) or one piece of it (streaming).
  connection(Stream& s, Timers& t, buffer_pool& conn_pool, buffer_pool& resp_pool, Handler& h,
             const server_config& cfg, server_stats& stats, Frames& frames) noexcept
      : s_(&s), t_(&t), conn_pool_(&conn_pool), resp_pool_(&resp_pool), h_(&h), cfg_(&cfg),
        stats_(&stats), frames_(frames) {}

  // Member coroutines take their frames from `Frames`.
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }

  vtr::task<void> run(io::cancel_token stop) {
    stop_ = stop;
    ++stats_->connections;
    if (!cfg_->valid()) {
      ++stats_->invalid_config;
      s_->close();
      co_return;
    }
    vtr::lease in = conn_pool_->try_acquire();
    if (in.empty()) {
      // No connection buffer: say so (503, from a response buffer) and close gracefully,
      // rather than close at once with the request unread (a reset, at the client a read
      // error with no cause).
      ++stats_->no_buffer;
      co_await send_error(503, "no connection buffer");
    } else {
      // Every request's frame is the same block (decision 0040): taken from the configured
      // allocator at the first request and kept until the connection ends, so a kept-alive
      // connection allocates no frame per request at this level.
      request_frames frames(frames_.get());
      for (std::uint32_t served = 0;
           served < cfg_->max_requests_per_connection && !stop.requested(); ++served) {
        // The last request this connection may carry is answered with Connection: close
        // (RFC 9112 9.6), so the client does not send another into the closing connection.
        last_ = served + 1 == cfg_->max_requests_per_connection;
        const bool keep = co_await one_request(std::allocator_arg, frames, in, stop);
        if (!keep)
          break;
      }
    }
    co_await finish(in, stop); // one call site (see `failure`)
  }

  // --- streaming (detail/server_body.hpp, detail/server_response.hpp) -----------------

  class read_phase;      // one deadline for every read of a phase
  class body_reader;     // the request body a streaming handler pulls
  class response_stream; // the response a streaming handler writes

private:
  enum class read_result : std::uint8_t { data, eof, timeout, failed };

  static constexpr bool streaming =
      requires(Handler& h, const request_head& hd, body_reader& b, response_stream& w) {
        { h.stream(hd, b, w) } -> std::same_as<vtr::task<void>>;
      };

  read_phase phase(time::instant at, io::cancel_token stop) noexcept { return {*t_, at, stop}; }

  static std::span<const char> chars(const vtr::lease& l) noexcept {
    return {reinterpret_cast<const char*>(l.bytes().data()), l.size()};
  }

  // The request (detail/server_head.hpp). A failure that is answered carries its status
  // and reason out to one send_error call per coroutine: Clang places an elided callee's
  // frame in its caller's frame once per call site.
  struct failure {
    std::uint16_t status = 0; // 0: close without answering
    const char* why = "";
  };
  // A buffered request's body, read into `in` behind the head (detail/server_head.hpp).
  struct body_read {
    bool ok = false;
    failure error{};
    std::size_t body_size = 0, consumed = 0; // consumed: bytes of `in` this request used
  };
  // What a buffered handler's response sends: `first`, then `second` when not empty;
  // neither when the response is held (decision 0052). `refund` holds a forwarded body's
  // budget charge until the sends are done.
  struct reply {
    failure error{};
    vtr::lease first, second;
    retained refund;
    bool keep = false, detached = false;
  };
  // The chunked body's decoding state, across reads.
  struct chunk_state {
    chunked_decoder dec;
    std::size_t raw = 0;     // next undecoded byte of `in`
    std::size_t trailer = 0; // trailer bytes kept after the decoded body
  };
  enum class chunk_step : std::uint8_t { more, done, failed };
  // Reads more input into `in` (appending), filling it at most to `room` bytes from the
  // start of its storage.
  auto read_more(vtr::lease& in, read_phase& ph, io::cancel_token stop, std::uint32_t room)
      -> vtr::task<read_result>;
  // Where reads into the connection buffer stop (detail/head_entries.hpp): the head
  // reserve is kept free, so a head that completes always finds room for its field
  // entries behind it, however much was read ahead. A buffered body of declared length
  // may use it (its reads stop at the body's end, so nothing is read ahead then).
  [[nodiscard]] std::uint32_t read_room(const vtr::lease& in) const noexcept {
    return detail::read_room(in, cfg_->limits.max_head);
  }
  // Where reads of a buffered chunked body stop, `decoded` bytes (head and body so far)
  // into `in`: the trailer reserve is kept free for the trailer entries, and what is read
  // past the body's end stays within read_room once the request is dropped from the front.
  [[nodiscard]] std::uint32_t chunked_room(const vtr::lease& in,
                                           std::size_t decoded) const noexcept {
    return detail::chunked_room(in, decoded, cfg_->limits.max_head, cfg_->limits.max_trailer);
  }
  // Parses the located head in `in`, its field entries right behind it
  // (detail::place_entries). Returns the bytes of `in` the head takes; 0 when it failed.
  std::size_t place_head(vtr::lease& in, head_parser& parser, request_head& head) const noexcept {
    return detail::place_entries(in, parser.head_size(), [&](alloc::span_arena& entries) {
      return parser.parse(chars(in), cfg_->limits, head, entries) == head_state::complete;
    });
  }
  using request_frames = vtr::alloc::single_instance_over<Frames>;
  vtr::task<bool> one_request(std::allocator_arg_t, request_frames&, vtr::lease& in,
                              io::cancel_token stop);
  vtr::task<bool> buffered_request(vtr::lease& in, std::size_t head_size, request_head& head,
                                   io::cancel_token stop);
  vtr::task<body_read> read_body(vtr::lease& in, std::size_t head_size, request_head& head,
                                 io::cancel_token stop);
  static chunk_step decode_chunks(vtr::lease& in, std::size_t head_size, std::size_t& body_size,
                                  chunk_state& ck, const limits& lim) noexcept;
  reply respond(vtr::lease& in, std::size_t head_size, const request_head& head, const body_read& b,
                io::cancel_token stop) noexcept;
  vtr::task<bool> stream_request(vtr::lease& in, std::size_t head_size, request_head& head,
                                 io::cancel_token stop);

  // The response (detail/server_response.hpp).
  bool write_head(vtr::lease& out, const response_fields& rs, body_kind kind, std::uint64_t length,
                  bool keep) const noexcept;
  std::size_t format_head_into(char (&h)[response::header_room], const response_fields& rs,
                               body_kind kind, std::uint64_t length, bool keep) const noexcept;
  template <class Put>
  static void put_prepared_fields(Put& put, std::string_view lines, bool no_content) noexcept;
  template <class Put>
  void format_head(Put&& put, const response_fields& rs, body_kind kind, std::uint64_t length,
                   bool keep, std::string_view date) const noexcept;
  vtr::task<bool> send(vtr::lease l, io::write_option o = io::write_option::none);
  vtr::task<bool> send_borrowed(std::span<const std::byte> data,
                                io::write_option o = io::write_option::none);
  vtr::task<bool> send_gather(vtr::lease g, io::write_option o = io::write_option::none);
  static constexpr io::write_option last_write(bool keep) noexcept {
    return keep ? io::write_option::none : io::write_option::flush_and_shutdown_write;
  }
  vtr::task<bool> send_raw(std::string_view s);
  vtr::task<void> send_error(std::uint16_t status, const char* why, vtr::lease* fallback = nullptr);
  vtr::lease error_response(std::uint16_t status, const char* why, vtr::lease* fallback) noexcept;
  vtr::task<void> finish(vtr::lease& scratch, io::cancel_token stop);
  // Pipelined responses (decision 0052): a buffered response whose next request is
  // already complete in the connection buffer is held and leaves with the next one's
  // (coalesced into the held response buffer while it has room). Every send passes what
  // is held first.
  bool next_request_complete(std::span<const char> rest) const noexcept;
  bool try_hold(vtr::lease& out) noexcept;

  Stream* s_;
  Timers* t_;
  buffer_pool* conn_pool_;
  buffer_pool* resp_pool_;
  Handler* h_;
  const server_config* cfg_;
  server_stats* stats_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  bool last_ = false;       // the request being served is the connection's last
  io::cancel_token stop_{}; // run()'s, for the sends
  vtr::lease held_;         // responses waiting to leave with the next one
};

} // namespace vtr::http

#include <vtr/http/detail/server_body.hpp>     // IWYU pragma: export
#include <vtr/http/detail/server_head.hpp>     // IWYU pragma: export
#include <vtr/http/detail/server_response.hpp> // IWYU pragma: export

namespace vtr::http {

// Serves one accepted stream to completion, the connection's frames from `frames` (any
// allocator of the family, the default pool if not given; a stateful one must outlive it).
template <io::byte_stream Stream, io::timer_service Timers, class Handler,
          vtr::frame_allocator_source Frames>
vtr::task<void> serve_connection(Stream s, Timers& t, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop, Frames& frames) {
  connection<Stream, Timers, Handler, Frames> c(s, t, conn_pool, resp_pool, h, cfg, stats, frames);
  co_await c.run(stop);
}
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_connection(Stream s, Timers& t, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop) {
  return serve_connection(std::move(s), t, conn_pool, resp_pool, h, cfg, stats, stop,
                          vtr::default_frames);
}

// Starts a task without awaiting it (exec::task_scope, the executor).
template <class Spawner>
concept spawner = requires(Spawner& s, vtr::task<void> t) { s.spawn(std::move(t)); };

// Accept loop; each accepted connection runs as a task `sp` spawns. At most
// `max_connections` are served at once; a further connection gets a 503 (with
// Retry-After: 1) and is closed. `stats` must outlive every connection task (it counts
// them).
// Every connection's frames (and the frame holding it) come from `frames`: any allocator of
// the family, the default pool if not given. A stateful one must outlive every connection.
template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner,
          vtr::frame_allocator_source Frames>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      Frames& frames) {
  struct counted {
    // The connection lives in this frame, which comes from `frames` like the rest.
    static vtr::task<void> run(std::allocator_arg_t, Frames& f, typename Listener::stream_type s,
                               Timers& t, buffer_pool& cp, buffer_pool& rp, Handler& h,
                               const server_config& cfg, server_stats& st, io::cancel_token stop) {
      {
        connection<typename Listener::stream_type, Timers, Handler, Frames> c(s, t, cp, rp, h, cfg,
                                                                              st, f);
        co_await c.run(stop);
      }
      --st.active;
    }
    // A rejected connection's graceful close (server_config::lingering_rejections): the
    // 503, FIN, then input discarded into the reply's own buffer until the client's FIN,
    // an error or the deadline.
    static vtr::task<void> reject(std::allocator_arg_t, Frames&, typename Listener::stream_type s,
                                  Timers& t, vtr::lease reply, const server_config& cfg,
                                  server_stats& st, io::cancel_token stop) {
      {
        io::linked_cancel_source src(stop);
        typename Timers::deadline dl(t, src.source(), t.now() + cfg.reject_timeout + cfg.linger);
        auto w = co_await s.write(std::move(reply), src.token());
        if (w.status && s.shutdown_write()) {
          vtr::lease drain = std::move(w.buffer);
          while (!drain.empty() && !src.token().requested()) {
            drain.clear();
            auto r = co_await s.read(std::move(drain), src.token());
            if (!r.status || *r.status == 0)
              break;
            drain = std::move(r.buffer);
          }
        }
        s.close();
      }
      --st.rejecting;
    }
  };
  if (!cfg.valid()) // nothing accepted: every connection would be closed at once
    co_return;
  while (!stop.requested()) {
    auto s = co_await l.accept(stop);
    if (!s) {
      const auto action = io::after_failed_accept(s.error());
      if (action == io::accept_action::stop)
        co_return;
      ++stats.accept_errors;
      if (action == io::accept_action::back_off)
        co_await io::pause_until(t, t.now() + cfg.accept_backoff, stop);
      continue;
    }
    if (stats.active >= max_connections) {
      // Tell the client why rather than closing without a word (RFC 9110 15.6.4). No
      // frame is needed: the write is awaited here, under a short deadline.
      ++stats.rejected_connections;
      static constexpr std::string_view busy = "HTTP/1.1 503 Service Unavailable\r\n"
                                               "Content-Length: 0\r\n"
                                               "Retry-After: 1\r\n"
                                               "Connection: close\r\n\r\n";
      vtr::lease reply = resp_pool.try_acquire(0);
      if (reply.capacity() >= busy.size()) {
        std::memcpy(reply.append(static_cast<std::uint32_t>(busy.size())).data(), busy.data(),
                    busy.size());
        if (stats.rejecting < cfg.lingering_rejections) {
          ++stats.rejecting;
          sp.spawn(counted::reject(std::allocator_arg, frames, std::move(*s), t, std::move(reply),
                                   cfg, stats, stop));
          continue;
        }
        io::cancel_source src;
        typename Timers::deadline dl(t, src, t.now() + cfg.reject_timeout);
        (void)co_await s->write(std::move(reply), src.token());
      }
      // Not always orderly: if the request has already arrived, closing with it unread
      // resets the connection (RFC 9293 3.10.4) right after the 503, and a client that
      // processes the reset first may see ECONNRESET instead. Lingering here would stall
      // the accept loop, which runs this inline: server_config::lingering_rejections
      // moves the close into a task of its own.
      s->close();
      continue;
    }
    // Responses are written whole, so Nagle only delays them (decision 0022); streams
    // that expose the option get it turned off.
    if constexpr (requires { s->set_nodelay(true); })
      s->set_nodelay(true);
    ++stats.active;
    sp.spawn(counted::run(std::allocator_arg, frames, std::move(*s), t, conn_pool, resp_pool, h,
                          cfg, stats, stop));
  }
}
template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop) {
  return serve(l, t, sp, conn_pool, resp_pool, h, cfg, stats, max_connections, stop,
               vtr::default_frames);
}

} // namespace vtr::http
