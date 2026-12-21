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
// Three kinds of handler, chosen at compile time (only the chosen path is instantiated):
//   - buffered: `void operator()(const request&, response&)`. The whole body is in the
//     connection buffer (its capacity bounds head plus body) and the response is built in
//     one response buffer. The handler may detach the request buffer against a retention
//     budget and forward it as the response body without a copy.
//   - buffered and awaited (decision 0102): `operator()(const request&, response&)`
//     returns an awaitable (awaited_result below), which the connection awaits from one
//     call site before it sends anything: the request as the buffered kind has it, the response
//     buffered in the response buffer until the awaitable completes, then sent as the
//     buffered kind's. The request and the response live in the connection's frame until
//     then. The awaitable is held there as a named object, so an elidable task type
//     (`vtr::task`) is not placed in the connection's frame (`web::router` returns one
//     whose handler frames live in the request's arena). While it waits, a request without
//     a body is watched for the peer's drop (request::stop(), connection::watch_peer).
//     One that pulls the body (pulling_handler) is called as soon as the head is in, the
//     body left unread for it to pull through request::streamed_body() (the body_reader
//     below), so the body need not fit the buffer; what it leaves is read and discarded
//     after it, and a body that fails is answered by its status (408, 400, 413) instead
//     of the handler's response, or, its peer gone, not answered at all.
//   - streaming: `task<void> stream(const request_head&, auto& body, auto& out)`. The body
//     is pulled piece by piece (`co_await body.read()`), so it need not fit the buffer and
//     a handler that stops reading stops the sender (TCP flow control does the rest); the
//     response is written in pieces, chunked when its length is not declared, each write
//     awaiting the transport.
// A handler that is awaited and also has `stream()` and `streams(head)` (mixed_handler,
// decision 0117 item 1) picks per request: the requests `streams` claims take the streaming
// path, the others the awaited (or pulling) one. Its streamed request's
// response_stream::stop() is requested when the server stops or, for a request without a
// body, when the peer closes or resets while the handler streams (the same watch as an
// awaited request's).
// A handler with a `unix_time()` member (seconds since 1970 from a wall clock, as
// std::int64_t, or as std::optional<std::int64_t> empty while the clock is not set:
// `dated_handler`, parser.hpp) gets a Date field on every response it has a time for (RFC
// 9110 6.6.1); without one, Date is omitted, as the RFC requires of a server without a
// clock.
//
// A handler may throw anything (decision 0096 item 19, the server's conversion boundary).
// The server catches it where it calls or awaits the handler, counts it
// (server_stats::handler_failures), calls the handler's
// `void on_failure(const request_head&, const std::exception*) noexcept` if it has one
// (nullptr for a type not derived from std::exception; an empty head when the handler took
// the request's arena, whose bytes the head's views name), and after the catch: before the
// response head went out, discards the response and answers `500` with an empty body
// (what() never reaches the client), the connection kept by the usual rules; after it,
// aborts the stream (io::abortable_stream; closed otherwise), so the client never takes
// the truncated body for a whole one. A buffered or awaited handler may answer its own
// failures instead of the bare 500 (decision 0105): a member
// `void failure_response(const request_head&, const std::exception*, response&) noexcept`
// is called inside the catch, after on_failure, with the response emptied to a 500, and
// what it writes and sets goes out as any response does (web's error handlers). It must
// not throw or suspend, and is called for a failure only before the head went out; a
// streaming handler's failures keep the bare 500. The request's arena is given back only after the
// catch (item 21). A request the parser refuses is a value, not a throw (item 4.3: a
// client sends one per request, so a throw would let it choose how often the server pays
// for one).
//
// The connection's parts are defined in detail headers included at the end: the request
// head and the buffered and streamed requests (detail/server_head.hpp), the streaming
// request body (detail/server_body.hpp), and the response, its sends and the graceful
// close (detail/server_response.hpp).
//
// A stream that carries the sources of its buffers (sources.hpp's http_sources) has its
// connection wait for a buffer that has run out, under the deadlines sources.hpp gives
// (detail/server_sources.hpp); any other is refused one at once, as above.
#pragma once

#include <concepts>
#include <cstring>
#include <exception>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/peer.hpp>
#include <vtr/http/prepared.hpp>
#include <vtr/http/server_config.hpp>
#include <vtr/http/sources.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http {

// A handler that puts the host's own fields on every response (decision 0108 item 17:
// Alt-Svc): `always_fields()` gives a field set prepared once (http::prepare or
// prepare_into, no status line) whose image outlives the server. Its lines are copied into
// each head after Server and Date, error answers included (http2's server takes the same
// set). It may not hold Server or Content-Type (the response's own), nor what a set may
// never hold (always_fields_ok). A compile-time choice: a server whose handler has none
// carries no code for it (strict pay-for-use).
template <class H>
concept fielded_handler = requires(const H& h) {
  { h.always_fields() } -> std::same_as<prepared_view>;
};

// Whether `handler`'s fields, if it has any, are a set a server may send: a connection
// whose handler's are not closes at once (counted in invalid_config), as for a config that
// is not valid().
template <class H>
constexpr bool handler_fields_ok(const H& handler) noexcept {
  if constexpr (fielded_handler<H>)
    return always_fields_ok(handler.always_fields());
  else
    return true;
}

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

// A request body pulled piece by piece, whichever server and HTTP version carries it: the
// type-erased face of a connection's body reader (http::connection::body_reader,
// http2::server_connection::body_reader), which must outlive it. What a handler whose server
// pulls the body (pulling_handler) reads a request's body through: request::streamed_body().
class body_stream {
public:
  using piece = io::result<std::span<const std::byte>>;
  template <class Reader>
  explicit body_stream(Reader& reader) noexcept : reader_(&reader), read_(&read_of<Reader>) {}

  // The next piece, borrowed until the next read(); an empty piece when the body has ended.
  // An error ends the body for good, and the server answers it, whatever the handler wrote
  // (408 for a body that stopped arriving, 413 for one over limits.max_body, 400 for bad
  // framing; nothing when the peer went away): the reader's comment says which.
  vtr::task<piece> read() { return read_(reader_); }

private:
  template <class Reader>
  static vtr::task<piece> read_of(void* reader) {
    return static_cast<Reader*>(reader)->read();
  }
  void* reader_;
  vtr::task<piece> (*read_)(void*);
};

// A handler whose server calls it as soon as a request's head is in, its body not yet read
// (an awaited handler, below, with `static constexpr bool pulls_body = true`): the request's
// `body` is empty and streamed_body() pulls the body, whose bytes reach the handler as they
// arrive (TCP's window, HTTP/2's stream window holding the sender while it is slow). What
// it does not read the server reads and discards after it (or, on HTTP/2, resets the
// stream). A compile-time choice: a server whose handler does not pull has none of it.
template <class H>
concept pulling_handler = requires { requires H::pulls_body; };

// A handler that picks its kind per request (decision 0117 item 1): with an awaited call
// operator and a streaming kind's `stream(head, body, out)` too, the server asks
// `streams(head)` once the head is parsed, and serves the request by the streaming kind's
// path when it says true, by the awaited (or pulling) path otherwise. A server whose
// handler has no `streams` compiles neither the choice nor a second path. http2 reuses it.
template <class H>
concept mixed_handler = requires(const H& h, const request_head& head) {
  { h.streams(head) } noexcept -> std::same_as<bool>;
};

namespace detail {
// What a request needs to give its buffer away (filled by the connection), and the body
// stream of a pulling handler's request with a body (nullptr otherwise).
struct detach_state {
  vtr::lease* in;
  buffer_pool* pool;
  std::size_t body_from, body_size, consumed;
  bool detached = false;
  body_stream* stream = nullptr;
};
} // namespace detail

// The request as a buffered handler sees it: the head (its bytes and field entries in the
// request's arena) and the complete body (borrowed from the connection buffer), for the
// duration of the handler call. To keep them longer, take_arena() and detach().
class request {
public:
  // `arena` is the request's arena (decision 0114 item 4: the connection's, or an HTTP/2
  // stream's), which must outlive the request; `stop` is the connection's (stop());
  // `out_taken`, when given, is set by take_arena() (the server's: after a take it reads
  // nothing of the head) and must outlive the request.
  request(const request_head& h, std::span<const std::byte> b, detail::detach_state* d,
          alloc::arena& arena, io::cancel_token stop = {}, bool* out_taken = nullptr) noexcept
      : head(h), body(b), d_(d), arena_(&arena), taken_(out_taken), stop_(stop) {}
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
  // The body to pull, for a pulling handler's request that has one (pulling_handler): the
  // request's `body` is then empty. nullptr for any other request.
  [[nodiscard]] http::body_stream* streamed_body() const noexcept {
    return d_ ? d_->stream : nullptr;
  }

  // The request's arena, for what the handler allocates for this request: its pages come
  // from the composition's alloc::arena_memory and go back when the request ends, with the
  // head's, unless the handler takes them. allocate() returns nullptr only when that memory
  // refuses (the arena has no ceiling of its own).
  [[nodiscard]] alloc::arena& arena() const noexcept { return *arena_; }
  // Makes `into` adopt the request's arena (alloc::arena::adopt): the head's bytes, its
  // fields and trailers and what was allocated from it then live until `into` is released
  // or destroyed, which may be before or after the response: the server reads nothing of
  // the head after a take (it read what it needs before the call), and a handler that
  // throws after one gives on_failure and failure_response an empty head. An exception
  // must not point into `into` when the unwinding releases it (a local's does, before the
  // catch). `into` holds no block and draws from the request's memory (`*arena().memory()`;
  // both asserted). The body stays in the connection buffer (detach() keeps it). The
  // request's arena is left empty, and what is allocated from it afterwards goes back when
  // the request ends. A handler gives the request's blocks away only this way, never by
  // releasing or adopting arena() itself.
  void take_arena(alloc::arena& into) const noexcept {
    into.adopt(*arena_);
    if (taken_ != nullptr)
      *taken_ = true;
  }
  // This request with its arena in `holder` instead, which must outlive the returned
  // request: its arena() is `holder`, and its take_arena() takes from it (the head stays in
  // the request's arena, so that take is not the server's to see).
  [[nodiscard]] request with_arena(alloc::arena& holder) const noexcept {
    return request(head, body, d_, holder, stop_);
  }
  // The server's stop for this connection: requested when the server stops, and for an
  // awaited handler's request without a body also when the peer drops while the handler
  // runs (its end of stream or a reset; connection::watch_peer). An awaited handler passes
  // it to what it awaits, so neither waits out the handler's own deadlines (a buffered
  // handler, which never suspends, has no use for it).
  [[nodiscard]] io::cancel_token stop() const noexcept { return stop_; }

  // Takes the connection buffer so the body outlives the call without a copy. The head
  // stays in the request's arena (take_arena controls its separate lifetime). Charged to
  // `budget`; the connection takes a fresh buffer. Empty (and `budget.refused`
  // counted) when the budget or the pool cannot cover it, when already detached, or while
  // the connection reads its buffer to watch for the peer's drop (an awaited handler's
  // request without a body).
  [[nodiscard]] retained detach(retention_budget& budget) const noexcept {
    retained r;
    if (!d_ || d_->detached || d_->in->empty()) {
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
  alloc::arena* arena_; // never null
  bool* taken_;         // set by take_arena(); null: no one asks
  io::cancel_token stop_;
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
  std::string_view content_type = default_content_type();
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
    char d[charconv::max_integer_chars<std::uint64_t>];
    return write({d, charconv::format_integer(v, d)});
  }
  // Drops the body written so far (a writer that could not finish its body answers
  // something else instead). A forwarded body stays.
  void clear_body() noexcept {
    if (!forwarded_)
      buf_->clear(buf_->headroom());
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

// What an awaited handler's call operator returns: an awaiter (await_ready, await_suspend,
// await_resume) or a type with a member operator co_await, whose result is discarded.
template <class R>
concept awaited_result =
    requires(R r) { r.await_ready(); } || requires(R r) { std::move(r).operator co_await(); };

struct server_stats {
  std::uint64_t connections = 0, requests = 0, bad_requests = 0, timeouts = 0,
                rejected_connections = 0, pipelined = 0, streamed = 0,
                oversized_heads = 0, // responses whose head did not fit: answered with 500
      no_buffer = 0,                 // connections with no connection buffer: answered with 503
      arena_refusals = 0,            // requests whose arena's memory refused: 503, closed
      accept_errors = 0,             // accepts that failed (not by stop or a peer's abort)
      invalid_status = 0, // handler statuses outside 200 to 599: answered with 500, closed
      batched = 0;        // responses held to leave with the next one (decision 0052)
  std::uint64_t invalid_config = 0; // connections closed at once: server_config::valid() false
  // Handlers that threw: answered 500 when no head had gone out, else the stream aborted.
  std::uint64_t handler_failures = 0;
  std::uint64_t active = 0;    // connections being served now
  std::uint64_t rejecting = 0; // rejected connections closing gracefully now
};

// `Frames` is where the connection's coroutine frames come from (its own, not a streaming
// handler's): any allocator of the family (decision 0040), the default pool by default. A
// stateful one is referenced and must outlive the connection (see the README for frames
// per request).
// Each request's arena (decision 0114 item 4) is the connection's one alloc::arena, over
// the composition's alloc::arena_memory (one per core; serve() makes one of its own when
// given none): the head's bytes and field entries, its trailers and what the handler
// allocates live there, and it is released when the request ends. A refusal of that
// memory is answered 503 (server_stats::arena_refusals); a head over limits.max_head, 431.
template <io::byte_stream Stream, io::timer_service Timers, class Handler,
          class Frames = vtr::alloc::default_pool>
class connection {
  static_assert(vtr::frame_allocator_source<Frames>);
  static_assert(http_sources<Stream> || !detail::names_http_sources<Stream>,
                "http: the stream has only part of the http_sources capability");
  // The stream carries the sources of its buffers (sources.hpp): the connection waits for
  // them. Every use is behind `if constexpr`; without it nothing of this is compiled.
  static constexpr bool sourced = http_sources<Stream>;
  // How a response body is delimited.
  enum class body_kind : std::uint8_t { length, chunked, until_close };

public:
  // `conn_pool` buffers hold one request head plus (buffered) body; `resp_pool` buffers
  // hold one response (buffered) or one piece of it (streaming); `memory` is what each
  // request's arena draws from. Every argument is referenced and must outlive the
  // connection, which is neither copied nor moved (its arena is not).
  connection(Stream& stream, Timers& timers, buffer_pool& conn_pool, buffer_pool& resp_pool,
             Handler& handler, const server_config& cfg, server_stats& stats, Frames& frames,
             alloc::arena_memory& memory) noexcept
      : s_(&stream), t_(&timers), conn_pool_(&conn_pool), resp_pool_(&resp_pool), h_(&handler),
        cfg_(&cfg), stats_(&stats), frames_(frames), arena_(memory) {
    if constexpr (sourced)
      detail::check_providers(stream, conn_pool, resp_pool);
  }
  connection(const connection&) = delete;
  connection& operator=(const connection&) = delete;

  // Member coroutines take their frames from `Frames`.
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }

  vtr::task<void> run(io::cancel_token stop) {
    stop_ = stop;
    ++stats_->connections;
    if (!cfg_->valid() || !handler_fields_ok(*h_)) {
      ++stats_->invalid_config;
      s_->close();
      co_return;
    }
    if constexpr (sourced) {
      if (co_await wait_request() == detail::storage_wait::ended) {
        s_->close();
        co_return;
      }
    }
    vtr::lease in = request_storage();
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

  static constexpr bool has_stream =
      requires(Handler& h, const request_head& hd, body_reader& b, response_stream& w) {
        { h.stream(hd, b, w) } -> std::same_as<vtr::task<void>>;
      };
  // Awaited, and streaming for the requests `streams(head)` claims (mixed_handler).
  static constexpr bool mixed = has_stream && mixed_handler<Handler> &&
                                requires(Handler& h, const request& rq, response& rs) {
                                  { h(rq, rs) } -> awaited_result;
                                };
  static constexpr bool streaming = has_stream && !mixed;
  // The buffered handler's call returns an awaitable (the header comment's second kind).
  static constexpr bool awaited =
      !streaming && requires(Handler& h, const request& rq, response& rs) {
        { h(rq, rs) } -> awaited_result;
      };
  // An awaited handler that pulls the body (pulling_handler): called once the head is in.
  static constexpr bool pulling = awaited && pulling_handler<Handler>;

  read_phase phase(time::instant at, io::cancel_token stop) noexcept { return {*t_, at, stop}; }

  // The waits of a connection whose stream carries its sources (detail/server_sources.hpp).
  // wait_request: the connection's buffer, under the initial idle deadline. wait_response:
  // a response buffer with `headroom`, under the response or write deadline under way.
  auto wait_request() -> vtr::task<detail::storage_wait>;
  auto wait_response(std::uint32_t headroom) -> vtr::task<detail::storage_wait>;
  template <class Source>
  auto wait_storage(Source& source, std::uint32_t headroom, time::instant until)
      -> vtr::task<detail::storage_wait>;
  class bounded_stop; // an awaited handler's stop, with the response's deadline
  using handler_stop_source =
      std::conditional_t<http_sources<Stream>, bounded_stop, io::linked_cancel_source>;
  // The connection's buffer, and a response buffer: what the wait before got, or without
  // sources one try of the pool. Empty when there is none.
  [[gnu::always_inline]] vtr::lease request_storage() noexcept {
    if constexpr (sourced)
      return std::move(s_->http_source_state().storage);
    else
      return conn_pool_->try_acquire();
  }
  [[gnu::always_inline]] vtr::lease response_storage(std::uint32_t headroom) noexcept {
    if constexpr (sourced)
      return std::move(s_->http_source_state().storage);
    else
      return resp_pool_->try_acquire(headroom);
  }
  // When a send that starts now is due.
  [[gnu::always_inline]] time::instant send_deadline() const noexcept {
    if constexpr (sourced)
      return s_->http_source_state().send_deadline(t_->now() + cfg_->write_timeout);
    else
      return t_->now() + cfg_->write_timeout;
  }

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
  // A pulling handler's request (pulled_request): its body's reader, and the stream the
  // handler pulls it through when the request has a body.
  struct pulled_body {
    body_reader* reader = nullptr;
    body_stream* stream = nullptr;
  };
  struct not_pulled {};
  // A buffered request's body, read into `in` behind the head (detail/server_head.hpp); a
  // pulling handler's is not read before the handler (`pulled`).
  struct body_read {
    bool ok = false;
    failure error{};
    std::size_t body_size = 0, consumed = 0; // consumed: bytes of `in` this request used
    [[no_unique_address]] std::conditional_t<pulling, pulled_body, not_pulled> pulled{};
  };
  // Whether `b` is a pulling handler's request with a body, which `in` holds the rest of.
  static constexpr bool unread(const body_read& b) noexcept {
    if constexpr (pulling)
      return b.pulled.stream != nullptr;
    else
      return false;
  }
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
  // Reads more input into `in` (appending, up to its capacity).
  auto read_more(vtr::lease& in, read_phase& ph, io::cancel_token stop) -> vtr::task<read_result>;
  // Parses the located head in `in` into the request's arena (arena_): the head's bytes are
  // copied there and parsed, so the head and its field entries live with the arena. The
  // failure to answer (503 when the arena's memory refused, the parser's status for a bad
  // head), or {} when parsed.
  failure parse_head(const vtr::lease& in, head_parser& parser, request_head& head) noexcept;
  // Parses the trailer section `text` into the request's arena (a copy of the bytes, then
  // their entries), as parse_trailers; a refusal of the arena's memory is 503.
  bool parse_trailers_into(std::string_view text, request_head& head, parse_error& err) noexcept;
  // The arena's memory's refusals so far: a parse that fails with more than it began with
  // failed for want of memory (the parser answers that 431, as a full arena), not for the
  // head's size. Read on either side of a call that does not suspend.
  [[nodiscard]] std::size_t refusals() const noexcept { return arena_.memory()->stats.refusals; }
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
  // As respond, for the awaited kind: the one place its handler is awaited. A pulling
  // handler's body is read to its end after the handler (what it left, discarded), and `b`
  // then says what of `in` the request used, or the body's failure to answer.
  vtr::task<reply> respond_awaited(vtr::lease& in, std::size_t head_size, const request_head& head,
                                   body_read& b, io::cancel_token stop);
  // A pulling handler's request: the handler called with the head and the body's stream,
  // then the response sent as buffered_request sends one.
  vtr::task<bool> pulled_request(vtr::lease& in, std::size_t head_size, request_head& head,
                                 io::cancel_token stop);
  // While an awaited handler runs: reads into `in`'s spare room, and requests `dropped` (the
  // handler's stop) when the peer ends its stream or the read fails, the peer gone. Data
  // (a pipelined request, appended to `in`) or `quit` ends it. Started by resuming its
  // handle, joined with `finished`.
  vtr::task<void> watch_peer(vtr::lease& in, io::cancel_source& dropped, io::cancel_token quit);
  // Awaits a task started without an await (its handle resumed): resumes the awaiter when
  // it finishes, then rethrows what it let escape.
  struct finished {
    vtr::task<void>& started;
    [[nodiscard]] bool await_ready() const noexcept { return started.done(); }
    void await_suspend(std::coroutine_handle<> caller) noexcept {
      started.handle().promise().continuation = caller;
    }
    void await_resume() { started.handle().promise().rethrow_failure(); }
  };
  // After the handler (either kind): the 500 that replaces what a handler that threw left,
  // the head, and what goes out (respond's second half). `is_head` and `keep_alive` are
  // the request head's, read before the handler ran: a handler may take the arena the head
  // lives in and free it.
  reply finish_reply(vtr::lease& in, vtr::lease& out, response& rs, const detail::detach_state& ds,
                     bool threw, bool is_head, bool keep_alive, const body_read& b,
                     io::cancel_token stop) noexcept;
  vtr::task<bool> stream_request(vtr::lease& in, std::size_t head_size, request_head& head,
                                 io::cancel_token stop);
  // A mixed handler's streamed request (decision 0117 item 6): its stop is the server's or
  // the peer's drop; a request without a body is watched for that drop (watch_peer, reading
  // into `in`'s spare room) while the handler streams. Set by start_watch before the
  // handler, ended by the handler's caller (`quit`, then `finished`).
  struct streamed_watch {
    std::optional<io::linked_cancel_source> stop; // the handler's: response_stream::stop()
    io::cancel_source quit;                       // ends the watch
    vtr::task<void> task;                         // watch_peer, while it runs
  };
  // Throws what the watch's frame allocation throws (inside the handler's catch).
  void start_watch(vtr::lease& in, const request_head& head);
  // The handler threw (decision 0096 item 19); called inside the catch, so it never
  // suspends: counts it and calls the handler's on_failure, when it has one, with the
  // exception (nullptr for one not derived from std::exception). on_failure and
  // failure_response get failed_head(head).
  void handler_failed(const request_head& head, const std::exception* what) noexcept;
  // `head`, or an empty head when the handler took the request's arena (arena_taken_): the
  // head's bytes went with it, and may be gone.
  const request_head& failed_head(const request_head& head) const noexcept;
  // The same for the buffered and awaited kinds, whose response no byte of has gone out:
  // when the handler has a failure_response, the response is discarded and handed to it,
  // and false is returned (the response stands); else true (finish_reply's bare 500).
  bool handler_failed(const request_head& head, const std::exception* what, response& rs,
                      vtr::lease& out) noexcept;
  // What a handler that threw left in `rs` and `out`, discarded: 500, no body, no fields.
  static void discard_failed(response& rs, vtr::lease& out) noexcept;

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
  // The arena of the request being served: its head and what is allocated for it, released
  // when the request ends (empty between requests, and once the handler took it).
  alloc::arena arena_;
  // The handler took arena_ (request::take_arena, or the body_reader's when it took
  // effect): the head's bytes went with it. Cleared when the request ends.
  bool arena_taken_ = false;
  bool last_ = false;       // the request being served is the connection's last
  bool abort_ = false;      // a streaming handler threw after its head: finish() resets
  io::cancel_token stop_{}; // run()'s, for the sends
  vtr::lease held_;         // responses waiting to leave with the next one
  // A mixed handler's streamed request's stop and peer watch (only a mixed handler's).
  [[no_unique_address]] std::conditional_t<mixed, streamed_watch, not_pulled> watch_{};
};

} // namespace vtr::http

#include <vtr/http/detail/server_body.hpp>     // IWYU pragma: export
#include <vtr/http/detail/server_head.hpp>     // IWYU pragma: export
#include <vtr/http/detail/server_response.hpp> // IWYU pragma: export
#include <vtr/http/detail/server_sources.hpp>  // IWYU pragma: export

namespace vtr::http {

// Serves one accepted stream to completion, the connection's frames from `frames` (any
// allocator of the family, the default pool if not given; a stateful one must outlive it)
// and each request's arena from `memory` (which must outlive it; when not given, one of
// the connection's own, its pages from the default pool).
template <io::byte_stream Stream, io::timer_service Timers, class Handler,
          vtr::frame_allocator_source Frames>
vtr::task<void> serve_connection(Stream stream, Timers& timers, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop, Frames& frames,
                                 alloc::arena_memory& memory) {
  connection<Stream, Timers, Handler, Frames> c(stream, timers, conn_pool, resp_pool, handler, cfg,
                                                stats, frames, memory);
  co_await c.run(stop);
}
template <io::byte_stream Stream, io::timer_service Timers, class Handler,
          vtr::frame_allocator_source Frames>
vtr::task<void> serve_connection(Stream s, Timers& t, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop, Frames& frames) {
  alloc::arena_memory memory{};
  connection<Stream, Timers, Handler, Frames> c(s, t, conn_pool, resp_pool, h, cfg, stats, frames,
                                                memory);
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

namespace detail {
// serve_with's `memory` when serve() is given none: each connection has an arena_memory of
// its own, in its frame. One in serve()'s frame would go when serve() returns (the listener
// closed), while the connections it spawned still run.
struct own_memory {};

// serve(), with every request's arena over `*memory` (alloc::arena_memory*), or over its
// connection's own (own_memory).
template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner,
          vtr::frame_allocator_source Frames, class Memory>
vtr::task<void> serve_with(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                           buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                           server_stats& stats, unsigned max_connections, io::cancel_token stop,
                           Frames& frames, Memory memory) {
  struct counted {
    // The connection lives in this frame, which comes from `frames` like the rest.
    static vtr::task<void> run(std::allocator_arg_t, Frames& f, typename Listener::stream_type s,
                               Timers& t, buffer_pool& cp, buffer_pool& rp, Handler& h,
                               const server_config& cfg, server_stats& st, alloc::arena_memory& m,
                               io::cancel_token stop) {
      {
        connection<typename Listener::stream_type, Timers, Handler, Frames> c(s, t, cp, rp, h, cfg,
                                                                              st, f, m);
        co_await c.run(stop);
      }
      --st.active;
    }
    // run(), over an arena_memory of the connection's own (pages from the default pool).
    static vtr::task<void> run_own(std::allocator_arg_t, Frames& f,
                                   typename Listener::stream_type s, Timers& t, buffer_pool& cp,
                                   buffer_pool& rp, Handler& h, const server_config& cfg,
                                   server_stats& st, io::cancel_token stop) {
      {
        alloc::arena_memory m{};
        connection<typename Listener::stream_type, Timers, Handler, Frames> c(s, t, cp, rp, h, cfg,
                                                                              st, f, m);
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
          sp.spawn(counted::reject(std::allocator_arg, frames, std::move(*s), timers,
                                   std::move(reply), cfg, stats, stop));
          continue;
        }
        io::cancel_source src;
        typename Timers::deadline dl(timers, src, timers.now() + cfg.reject_timeout);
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
    if constexpr (std::is_same_v<Memory, own_memory>) {
      (void)memory;
      sp.spawn(counted::run_own(std::allocator_arg, frames, std::move(*s), timers, conn_pool,
                                resp_pool, handler, cfg, stats, stop));
    } else {
      sp.spawn(counted::run(std::allocator_arg, frames, std::move(*s), timers, conn_pool, resp_pool,
                            handler, cfg, stats, *memory, stop));
    }
  }
}
} // namespace detail

// Accept loop; each accepted connection runs as a task `sp` spawns. At most
// `max_connections` are served at once; a further connection gets a 503 (with
// Retry-After: 1) and is closed. `stats` must outlive every connection task (it counts
// them).
// Every connection's frames (and the frame holding it) come from `frames`: any allocator of
// the family, the default pool if not given. A stateful one must outlive every connection.
// Every request's arena draws from `memory` (alloc::arena_memory: the composition's, one
// per core, which must outlive every connection; when not given, each connection has one
// of its own whose pages come from the default pool).
template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner,
          vtr::frame_allocator_source Frames>
vtr::task<void> serve(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      Frames& frames, alloc::arena_memory& memory) {
  return detail::serve_with(listener, timers, sp, conn_pool, resp_pool, handler, cfg, stats,
                            max_connections, stop, frames, &memory);
}
template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner,
          vtr::frame_allocator_source Frames>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      Frames& frames) {
  return detail::serve_with(l, t, sp, conn_pool, resp_pool, h, cfg, stats, max_connections, stop,
                            frames, detail::own_memory{});
}
template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop) {
  return serve(l, t, sp, conn_pool, resp_pool, h, cfg, stats, max_connections, stop,
               vtr::default_frames);
}

} // namespace vtr::http
