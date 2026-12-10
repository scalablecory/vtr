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
#pragma once

#include <concepts>
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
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
  // (one frame from `frames` and one timer): it writes the 503, shuts down writing and
  // discards input for up to `reject_timeout` + `linger`, so a request already received
  // does not turn the close into a reset (RFC 9293 3.10.4) that the client may see
  // instead of the 503. With 0, or while that many linger, the accept loop writes the
  // 503 itself and closes at once (the hazard in the README). Size `frames` and the
  // timer heap for max_connections + this.
  unsigned lingering_rejections = 0;
  // Where each connection's coroutine frames come from (the server's own, not a streaming
  // handler's): nullptr is the profile default. A frame_pool_set sized for the connections
  // makes them bounded and O(1) (see the README for frames per request).
  vtr::frame_resource* frames = nullptr;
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
  template <io::byte_stream, io::timer_service, class>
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
  // RFC 9110 15: a status code is 100 to 599. Any other is never sent: the connection
  // answers 500 instead (if nothing went out yet) and closes.
  [[nodiscard]] bool valid_status() const noexcept { return status >= 100 && status <= 599; }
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
  template <io::byte_stream, io::timer_service, class>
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

private:
  template <io::byte_stream, io::timer_service, class>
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
      timer_failures = 0,            // reads and sends failed: their deadline could not be armed
      invalid_status = 0;      // handler statuses outside 100 to 599: answered with 500, closed
  std::uint64_t active = 0;    // connections being served now
  std::uint64_t rejecting = 0; // rejected connections closing gracefully now
};

template <io::byte_stream Stream, io::timer_service Timers, class Handler>
class connection {
  // How a response body is delimited.
  enum class body_kind : std::uint8_t { length, chunked, until_close };

public:
  // `conn_pool` buffers hold one request head plus (buffered) body; `resp_pool` buffers
  // hold one response (buffered) or one piece of it (streaming).
  connection(Stream& s, Timers& t, buffer_pool& conn_pool, buffer_pool& resp_pool, Handler& h,
             const server_config& cfg, server_stats& stats) noexcept
      : s_(&s), t_(&t), conn_pool_(&conn_pool), resp_pool_(&resp_pool), h_(&h), cfg_(&cfg),
        stats_(&stats) {}

  // Member coroutines take their frames from `server_config::frames`.
  [[nodiscard]] vtr::frame_resource* coroutine_frame_resource() const noexcept {
    return cfg_->frames;
  }

  vtr::task<void> run(io::cancel_token stop) {
    stop_ = stop;
    ++stats_->connections;
    vtr::lease in = conn_pool_->try_acquire();
    if (in.empty()) {
      // No connection buffer: say so (503, from a response buffer) and close gracefully,
      // rather than close at once with the request unread (a reset, at the client a read
      // error with no cause).
      ++stats_->no_buffer;
      co_await send_error(503, "no connection buffer");
      co_await finish(in, stop);
      co_return;
    }
    for (std::uint32_t served = 0; served < cfg_->max_requests_per_connection && !stop.requested();
         ++served) {
      // The last request this connection may carry is answered with Connection: close
      // (RFC 9112 9.6), so the client does not send another one into the closing connection.
      last_ = served + 1 == cfg_->max_requests_per_connection;
      const bool keep = co_await one_request(in, stop);
      if (!keep)
        break;
    }
    co_await finish(in, stop);
  }

  // --- streaming ---------------------------------------------------------------------------

  // The request body, pulled by a streaming handler. Each piece is borrowed from the
  // connection buffer until the next read(); an empty piece means the body ended (then
  // trailers() holds a chunked body's trailer fields). An error ends the body for good:
  // timed_out (408 is answered if the response has not started), invalid_argument
  // (malformed framing, 400/413/431), connection_reset (the peer went away).
  // One deadline for every read of a phase (the idle wait, a request head, a body, the
  // lingering close): armed at the first read that needs it, so a head that arrives whole
  // arms none, and one that arrives in many pieces arms one, not one per read.
  class read_phase {
  public:
    read_phase(Timers& t, time::instant at, io::cancel_token stop) noexcept
        : t_(&t), at_(at), stop_(stop) {}
    read_phase(const read_phase&) = delete;
    // False if the timer heap is full: the read would have no bound. Nothing is armed or
    // registered with `stop` until the first call.
    bool arm() noexcept {
      if (!armed_)
        armed_.emplace(*t_, at_, stop_);
      return armed_->dl.active();
    }
    // The token for a read; arm() first.
    io::cancel_token token() noexcept { return armed_->src.token(); }
    // Starts the next phase (one object serves the idle wait and then the head, which
    // keeps the coroutine frame small).
    void restart(time::instant at) noexcept {
      armed_.reset();
      at_ = at;
    }

  private:
    struct armed {
      armed(Timers& t, time::instant at, io::cancel_token stop) noexcept
          : src(stop), dl(t, src.source(), at) {}
      io::linked_cancel_source src;
      typename Timers::deadline dl;
    };
    Timers* t_;
    time::instant at_;
    io::cancel_token stop_;
    std::optional<armed> armed_;
  };

  class body_reader {
  public:
    vtr::task<io::result<std::span<const std::byte>>> read() {
      if (error_)
        co_return std::unexpected(*error_);
      compact();
      if (finished_)
        co_return std::span<const std::byte>{};
      if (!continued_) {
        continued_ = true;
        // 100-continue only once the handler wants the body, and only if the client is
        // still waiting for it (nothing beyond the head has arrived).
        if (head_->expect_continue && in_->size() == h_) {
          if (!co_await c_->send_raw("HTTP/1.1 100 Continue\r\n\r\n"))
            co_return fail(io::error::connection_reset, 0, "");
        }
      }
      auto* base = in_->bytes().data();
      for (;;) {
        const std::size_t s = h_ + kept_;
        if (head_->body == framing::length) {
          if (remaining_ == 0) {
            finished_ = true;
            co_return std::span<const std::byte>{};
          }
          if (in_->size() > s) {
            const std::size_t n =
                static_cast<std::size_t>(std::min<std::uint64_t>(in_->size() - s, remaining_));
            remaining_ -= n;
            received_ += n;
            raw_ = s + n;
            co_return std::span<const std::byte>(base + s, n);
          }
        } else if (ended_) {
          // The last chunk and the trailer section are in (compacted behind the head).
          parse_error e;
          if (!parse_trailers({reinterpret_cast<const char*>(base) + h_, kept_}, c_->cfg_->limits,
                              *head_, e))
            co_return fail(io::error::invalid_argument, e.status, e.reason);
          finished_ = true;
          co_return std::span<const std::byte>{};
        } else if (in_->size() > s) {
          auto res =
              dec_.feed({reinterpret_cast<char*>(base) + s, in_->size() - s}, c_->cfg_->limits);
          if (res.failed)
            co_return fail(io::error::invalid_argument, dec_.error().status, dec_.error().reason);
          raw_ = s + res.consumed;
          if (res.trailer_size) {
            pend_from_ = s + res.trailer_from;
            pend_len_ = res.trailer_size;
          }
          ended_ = res.done;
          if (res.produced) {
            received_ += res.produced;
            co_return std::span<const std::byte>(base + s, res.produced);
          }
          compact();
          continue; // ended, or the input was a partial line: decide again
        }
        if (in_->tailroom() == 0)
          co_return fail(io::error::invalid_argument, 431, "chunk line or trailers too large");
        const auto r = co_await c_->read_more(*in_, phase_, stop_);
        base = in_->bytes().data();
        if (r == read_result::timeout) {
          ++c_->stats_->timeouts;
          co_return fail(io::error::timed_out, 408, "request body timeout");
        }
        if (r != read_result::data)
          co_return fail(io::error::connection_reset, 0, "");
      }
    }
    [[nodiscard]] bool done() const noexcept { return finished_; }
    [[nodiscard]] std::uint64_t received() const noexcept { return received_; }
    [[nodiscard]] std::span<const field> trailers() const noexcept { return head_->trailers(); }

  private:
    friend class connection;
    body_reader(connection* c, vtr::lease* in, std::size_t head_size, request_head* head,
                time::instant deadline, io::cancel_token stop) noexcept
        : c_(c), in_(in), head_(head), h_(head_size), raw_(head_size),
          phase_(*c->t_, deadline, stop), stop_(stop),
          remaining_(head->body == framing::length ? head->content_length : 0),
          finished_(head->body == framing::none) {}

    io::result<std::span<const std::byte>> fail(io::error e, std::uint16_t status,
                                                const char* why) noexcept {
      error_ = e;
      status_ = status;
      why_ = why;
      return std::unexpected(e);
    }
    // Drops the piece handed out last: kept trailer bytes move down behind the head, the
    // unprocessed rest behind them.
    void compact() noexcept {
      auto* base = in_->bytes().data();
      std::size_t dst = h_ + kept_;
      if (pend_len_) {
        std::memmove(base + dst, base + pend_from_, pend_len_);
        kept_ += pend_len_;
        dst += pend_len_;
        pend_len_ = 0;
      }
      const std::size_t rest = in_->size() - raw_;
      if (dst != raw_)
        std::memmove(base + dst, base + raw_, rest);
      in_->trim_back(static_cast<std::uint32_t>(in_->size() - (dst + rest)));
      raw_ = dst;
    }

  public:
    [[nodiscard]] vtr::frame_resource* coroutine_frame_resource() const noexcept {
      return c_->cfg_->frames;
    }

  private:
    connection* c_;
    vtr::lease* in_;
    request_head* head_;
    std::size_t h_;                            // head size: the head stays at the front
    std::size_t kept_ = 0;                     // trailer bytes kept behind the head
    std::size_t raw_;                          // first byte not yet processed
    std::size_t pend_from_ = 0, pend_len_ = 0; // trailer bytes from the last feed
    read_phase phase_;                         // the body timeout, for every read of the body
    io::cancel_token stop_;
    std::uint64_t remaining_; // Content-Length bytes still to come
    std::uint64_t received_ = 0;
    chunked_decoder dec_;
    std::optional<io::error> error_;
    std::uint16_t status_ = 0;
    const char* why_ = "";
    bool finished_, ended_ = false, continued_ = false;
  };

  // The response of a streaming handler. Set status, content_type, fields and optionally
  // content_length before the first write; the head goes out with the first flush. Writes
  // are coalesced into response buffers and each full buffer is sent before write returns
  // (backpressure). Without a declared length the body is chunked (HTTP/1.1) or delimited
  // by close (HTTP/1.0); a response finished before anything was flushed gets a
  // Content-Length instead. finish() is called for the handler if it returns without.
  // A write returning false means the connection failed: stop writing.
  class response_stream : public response_fields {
  public:
    static constexpr std::uint64_t unknown_length = ~std::uint64_t{0};
    static constexpr unsigned max_trailers = 4;
    std::uint64_t content_length = unknown_length;

    // A trailer field sent after a chunked body; refused when full, and dropped if the
    // body turns out not to be chunked. Name and value are borrowed until finish() returns:
    // a handler that does not call finish() must pass storage that outlives it (literals).
    bool add_trailer(std::string_view name, std::string_view value) noexcept {
      if (trailer_count_ == max_trailers || !valid_field(name, value) ||
          detail::owned_by_connection(name, prepared_for::response, 0))
        return false;
      trailers_[trailer_count_++] = {name, value};
      return true;
    }
    vtr::task<bool> write(std::string_view s) {
      co_return co_await write(std::span(reinterpret_cast<const std::byte*>(s.data()), s.size()));
    }
    vtr::task<bool> write(std::span<const std::byte> data) {
      if (!admit(data.size()))
        co_return false;
      co_return co_await copy_in(data);
    }
    // Sends an owned buffer as the next piece of the body, without copying it when it has
    // room for chunk framing (18 bytes of headroom, 2 of tailroom).
    vtr::task<bool> write(vtr::lease l) {
      if (!admit(l.size()))
        co_return false;
      co_return co_await write_lease(std::move(l));
    }
    // Sends borrowed bytes: the caller's memory must stay valid until this returns, and is
    // not copied into a response buffer when the bytes do not fit one (what fits is
    // copied, as write(span) does). What is buffered, and the head, go first. A chunked
    // body frames them with two small sends around them.
    vtr::task<bool> write_borrowed(std::span<const std::byte> data) {
      if (!admit(data.size()))
        co_return false;
      co_return co_await send_from(data);
    }
    // Gives up on the response: nothing more is sent (a chunked body gets no last chunk,
    // a declared length stays unmet) and the connection closes, so the client sees the
    // body cut short rather than complete. For a handler whose source failed midway.
    void abort() noexcept {
      finished_ = true;
      failed_ = true;
      keep_ = false;
      pending_ = {};
    }

  private:
    // Every write passes here first: bytes beyond a declared length are refused before
    // any of them is sent, failing the response (the connection closes), since sending
    // them would put them where the client reads the next response.
    bool admit(std::size_t n) noexcept {
      if (failed_)
        return false;
      if (content_length != unknown_length &&
          (accepted_ > content_length || n > content_length - accepted_))
        return fail();
      accepted_ += n;
      return true;
    }
    vtr::task<bool> copy_in(std::span<const std::byte> data) {
      while (!data.empty()) {
        if (failed_)
          co_return false;
        if (!ensure_buffer())
          co_return fail();
        const std::size_t room = pending_.tailroom() - chunk_tail;
        const std::size_t n = std::min(room, data.size());
        std::memcpy(pending_.append(static_cast<std::uint32_t>(n)).data(), data.data(), n);
        data = data.subspan(n);
        if (pending_.tailroom() == chunk_tail && !co_await send_pending(io::write_option::none))
          co_return false;
      }
      co_return !failed_;
    }
    vtr::task<bool> write_lease(vtr::lease l) {
      if (failed_)
        co_return false;
      if (l.size() == 0)
        co_return true;
      // The first content with nothing buffered: the head goes in front of it, in the
      // lease's own headroom when it fits, so head and content leave in one send.
      if (!head_sent_ && pending_.empty() && !head_only_ && !empty_content()) {
        if (!started_)
          start(); // with content: only picks the framing
        if (head_in_front(l)) {
          if (!co_await c_->send(std::move(l)))
            co_return fail();
          co_return true;
        }
      }
      if (!co_await send_pending(io::write_option::none))
        co_return false;
      if (!started_ || l.headroom() < chunk_head || l.tailroom() < chunk_tail)
        co_return co_await copy_in(std::span<const std::byte>(l.bytes()));
      written_ += l.size();
      if (head_only_)
        co_return true;
      if (kind_ == body_kind::chunked)
        frame_chunk(l);
      if (!co_await c_->send(std::move(l)))
        co_return fail();
      co_return true;
    }
    vtr::task<bool> send_from(std::span<const std::byte> data) {
      if (failed_)
        co_return false;
      if (data.empty())
        co_return true;
      if (!ensure_buffer())
        co_return fail();
      if (data.size() <= pending_.tailroom() - chunk_tail)
        co_return co_await copy_in(data);
      if (!co_await send_pending(io::write_option::none))
        co_return false;
      written_ += data.size();
      if (head_only_)
        co_return true;
      if (kind_ == body_kind::chunked) {
        // One send where the buffer can hold the gather table: the chunk's size line, the
        // borrowed bytes and their CRLF (io::write_all_gather: one write_gather on a
        // stream that has it, three writes on one that does not).
        vtr::lease g = resp_pool().try_acquire();
        if (g.empty())
          co_return fail();
        if (io::gather::begin(g)) {
          char line[chunk_head];
          const std::size_t n = chunk_size_line(data.size(), line);
          static constexpr char crlf[2] = {'\r', '\n'};
          const bool built = io::gather::add_copy(g, std::as_bytes(std::span(line, n))) &&
                             io::gather::add_borrowed(g, data) &&
                             io::gather::add_copy(g, std::as_bytes(std::span(crlf)));
          if (built) {
            if (!co_await c_->send_gather(std::move(g)))
              co_return fail();
            co_return true;
          }
        }
      }
      if (kind_ == body_kind::chunked) {
        vtr::lease h = resp_pool().try_acquire(chunk_head);
        if (h.empty())
          co_return fail();
        frame_chunk_head(h, data.size());
        if (!co_await c_->send(std::move(h)))
          co_return fail();
      }
      if (!co_await c_->send_borrowed(data))
        co_return fail();
      if (kind_ == body_kind::chunked) {
        static constexpr char crlf[2] = {'\r', '\n'};
        if (!co_await c_->send_borrowed(std::as_bytes(std::span(crlf))))
          co_return fail();
      }
      co_return true;
    }

  public:
    // Sends what is buffered (and the head, the first time).
    // The send carries write_option::flush (decision 0027): the stream sends at once what it
    // would hold (TCP: Nagle's algorithm).
    vtr::task<bool> flush() { return send_pending(io::write_option::flush); }
    // Sends what is buffered (and the head, the first time).
    vtr::task<bool> send_pending(io::write_option o) {
      if (failed_)
        co_return false;
      if (!head_sent_) { // (write(lease) may have started the response without sending)
        if (!ensure_buffer())
          co_return fail();
        if (!started_)
          start();
      }
      if (pending_.empty())
        co_return true;
      vtr::lease l = std::move(pending_);
      if (!finish_head(l))
        co_return fail();
      if (l.size() == 0)
        co_return true;
      if (!co_await c_->send(std::move(l), o))
        co_return fail();
      co_return true;
    }
    // Ends the body (last chunk and trailers when chunked).
    vtr::task<bool> finish() {
      if (finished_)
        co_return !failed_;
      finished_ = true;
      if (failed_)
        co_return false;
      if (!started_) {
        // Nothing flushed yet: send it all with a Content-Length.
        if (content_length == unknown_length)
          content_length = pending_.empty() ? 0 : pending_.size();
        if (!ensure_buffer())
          co_return fail();
        start();
      }
      vtr::lease l = std::move(pending_);
      if (l.empty())
        l = resp_pool().try_acquire(chunk_head);
      if (l.empty() || !finish_head(l))
        co_return fail();
      if (kind_ == body_kind::chunked && !head_only_) {
        // The last chunk and trailers, in the same buffer when they fit.
        if (!append_last(l)) {
          if (l.size() && !co_await c_->send(std::move(l)))
            co_return fail();
          l = resp_pool().try_acquire();
          if (l.empty() || !append_last(l))
            co_return fail();
        }
      }
      // The response's last send: when the connection closes after it, the close goes
      // with it (decision 0027).
      if (l.size() && !co_await c_->send(std::move(l), connection::last_write(keep())))
        co_return fail();
      // The declared length was not met: the connection must close. Not for HEAD: its
      // Content-Length is what GET would send (RFC 9110 9.3.2, 8.6), with no body to meet it.
      if (content_length != unknown_length && written_ != content_length && !head_only_)
        failed_ = true;
      co_return !failed_;
    }
    [[nodiscard]] bool started() const noexcept { return started_; }
    [[nodiscard]] std::uint64_t written() const noexcept { return written_; }

  private:
    friend class connection;
    static constexpr std::uint32_t chunk_head = 18; // 16 hex digits and CR LF
    static constexpr std::uint32_t chunk_tail = 2;
    response_stream(connection* c, bool head_only, bool http10) noexcept
        : c_(c), head_only_(head_only), http10_(http10) {}

    buffer_pool& resp_pool() const noexcept { return *c_->resp_pool_; }
    bool fail() noexcept {
      failed_ = true;
      return false;
    }
    bool ensure_buffer() noexcept {
      if (!pending_.empty())
        return true;
      pending_ =
          resp_pool().try_acquire(head_sent_ ? chunk_head : response::header_room + chunk_head);
      return !pending_.empty() && pending_.tailroom() > chunk_tail;
    }
    void start() noexcept {
      started_ = true;
      if (empty_content()) {
        head_only_ = true;
        kind_ = body_kind::length;
        content_length = unknown_length;
        return;
      }
      if (content_length != unknown_length)
        kind_ = body_kind::length;
      else if (http10_)
        kind_ = body_kind::until_close;
      else
        kind_ = body_kind::chunked;
    }
    // Frames the body in `l` as a chunk and, the first time, puts the head in front.
    bool finish_head(vtr::lease& l) noexcept {
      if (!head_sent_ && !valid_status()) {
        invalid_status_ = true;
        return false;
      }
      written_ += l.size();
      if (head_only_)
        l.clear(l.headroom());
      else if (kind_ == body_kind::chunked && l.size())
        frame_chunk(l);
      if (head_sent_)
        return true;
      head_sent_ = true;
      head_failed_ = !c_->write_head(l, *this, kind_, content_length, keep());
      return !head_failed_;
    }
    // The first content, nothing buffered: frames `l` and puts the head in front of it, in
    // its own headroom, formatting the head once (on this function's stack, not in the
    // coroutine frame). False, with `l` unchanged, when they do not fit there or the
    // status is invalid (the ordinary path then reports it).
    bool head_in_front(vtr::lease& l) noexcept {
      const bool chunked = kind_ == body_kind::chunked;
      const std::size_t frame = chunked ? chunk_head : 0;
      if (!valid_status() || l.headroom() < frame || (chunked && l.tailroom() < chunk_tail))
        return false;
      char h[response::header_room];
      const std::size_t n = c_->format_head_into(h, *this, kind_, content_length, keep());
      if (n > sizeof h || l.headroom() < n + frame)
        return false;
      written_ += l.size();
      if (chunked)
        frame_chunk(l);
      std::memcpy(l.prepend(static_cast<std::uint32_t>(n)).data(), h, n);
      head_sent_ = true;
      return true;
    }
    // A chunk's size line alone (for a chunk whose data is sent from elsewhere).
    // The chunk-size line for `size` (hex digits, CR LF) into `out`; returns its length.
    static std::size_t chunk_size_line(std::size_t size, char (&out)[chunk_head]) noexcept {
      char hex[16];
      std::size_t n = 0;
      for (std::uint64_t v = size; v || n == 0; v >>= 4)
        hex[n++] = "0123456789abcdef"[v & 15];
      for (std::size_t i = 0; i < n; ++i)
        out[i] = hex[n - 1 - i];
      out[n] = '\r';
      out[n + 1] = '\n';
      return n + 2;
    }
    static void frame_chunk_head(vtr::lease& l, std::size_t size) noexcept {
      char line[chunk_head];
      const std::size_t n = chunk_size_line(size, line);
      std::memcpy(l.append(static_cast<std::uint32_t>(n)).data(), line, n);
    }
    static void frame_chunk(vtr::lease& l) noexcept {
      char hex[16];
      int n = 0;
      for (std::uint64_t v = l.size(); v || n == 0; v >>= 4)
        hex[n++] = "0123456789abcdef"[v & 15];
      auto p = l.prepend(static_cast<std::uint32_t>(n + 2));
      for (int i = 0; i < n; ++i)
        p[static_cast<std::size_t>(i)] = std::byte(hex[n - 1 - i]);
      p[static_cast<std::size_t>(n)] = std::byte{'\r'};
      p[static_cast<std::size_t>(n) + 1] = std::byte{'\n'};
      std::memcpy(l.append(2).data(), "\r\n", 2);
    }
    bool append_last(vtr::lease& l) noexcept {
      std::size_t need = 5;
      for (unsigned i = 0; i < trailer_count_; ++i)
        need += trailers_[i].name.size() + trailers_[i].value.size() + 4;
      if (l.tailroom() < need)
        return false;
      auto put = [&](std::string_view s) {
        std::memcpy(l.append(static_cast<std::uint32_t>(s.size())).data(), s.data(), s.size());
      };
      put("0\r\n");
      for (unsigned i = 0; i < trailer_count_; ++i) {
        put(trailers_[i].name);
        put(": ");
        put(trailers_[i].value);
        put("\r\n");
      }
      put("\r\n");
      return true;
    }
    [[nodiscard]] bool keep() const noexcept {
      return keep_ && !close && kind_ != body_kind::until_close;
    }

  public:
    [[nodiscard]] vtr::frame_resource* coroutine_frame_resource() const noexcept {
      return c_->cfg_->frames;
    }

  private:
    connection* c_;
    vtr::lease pending_;
    field trailers_[max_trailers]{};
    unsigned trailer_count_ = 0;
    std::uint64_t written_ = 0;
    std::uint64_t accepted_ = 0; // body bytes the handler has written (admit)
    body_kind kind_ = body_kind::length;
    bool keep_ = true, head_only_, http10_, started_ = false, head_sent_ = false, finished_ = false,
         failed_ = false;
    bool head_failed_ = false;    // the head did not fit: nothing went out, a 500 can still go
    bool invalid_status_ = false; // status outside 100 to 599: nothing went out, likewise
  };

private:
  enum class read_result : std::uint8_t { data, eof, timeout, failed };

  static constexpr bool streaming =
      requires(Handler& h, const request_head& hd, body_reader& b, response_stream& w) {
        { h.stream(hd, b, w) } -> std::same_as<vtr::task<void>>;
      };

  read_phase phase(time::instant at, io::cancel_token stop) noexcept { return {*t_, at, stop}; }

  // Reads more input into `in` (appending) until the phase's deadline.
  vtr::task<read_result> read_more(vtr::lease& in, read_phase& ph, io::cancel_token stop) {
    if (in.tailroom() == 0)
      co_return read_result::failed;
    if (!ph.arm()) {
      // Without its deadline a read could wait forever (a slow sender): fail it instead.
      ++stats_->timer_failures;
      co_return read_result::failed;
    }
    auto c = co_await s_->read(std::move(in), ph.token());
    in = std::move(c.buffer);
    if (!c.status) {
      if (c.status.error() == io::error::canceled && !stop.requested())
        co_return read_result::timeout;
      co_return read_result::failed;
    }
    co_return *c.status == 0 ? read_result::eof : read_result::data;
  }

  static std::span<const char> chars(const vtr::lease& l) noexcept {
    return {reinterpret_cast<const char*>(l.bytes().data()), l.size()};
  }

  // Serves one request from `in` (which may already hold pipelined bytes). Returns whether
  // the connection stays open.
  vtr::task<bool> one_request(vtr::lease& in, io::cancel_token stop) {
    head_parser parser;
    request_head head;
    const limits& lim = cfg_->limits;
    // Wait for the first byte under the idle timeout, the rest of the head under the head
    // timeout.
    read_phase head_phase = phase(t_->now() + cfg_->idle_timeout, stop);
    if (in.size() == 0) {
      in.clear();
      const auto r = co_await read_more(in, head_phase, stop);
      if (r != read_result::data)
        co_return false;
    } else {
      ++stats_->pipelined;
    }
    head_phase.restart(t_->now() + cfg_->head_timeout);
    head_state hs;
    while ((hs = parser.feed(chars(in), lim, head)) == head_state::incomplete) {
      if (in.tailroom() == 0) {
        co_await send_error(431, "request head too large");
        co_return false;
      }
      const auto r = co_await read_more(in, head_phase, stop);
      if (r == read_result::timeout) {
        ++stats_->timeouts;
        co_await send_error(408, "request head timeout");
        co_return false;
      }
      if (r != read_result::data)
        co_return false;
    }
    if (hs == head_state::failed) {
      ++stats_->bad_requests;
      co_await send_error(parser.error().status, parser.error().reason);
      co_return false;
    }
    if constexpr (streaming)
      co_return co_await stream_request(in, parser.head_size(), head, stop);
    else
      co_return co_await buffered_request(in, parser.head_size(), head, stop);
  }

  vtr::task<bool> buffered_request(vtr::lease& in, std::size_t head_size, request_head& head,
                                   io::cancel_token stop) {
    const limits& lim = cfg_->limits;
    // Body. The head and decoded body (then trailers) stay contiguous in `in`.
    const time::instant body_deadline = t_->now() + cfg_->body_timeout;
    std::size_t body_size = 0, consumed = head_size; // consumed: bytes of `in` used by this request
    if (head.body != framing::none && head.expect_continue && in.size() == head_size) {
      if (!co_await send_raw("HTTP/1.1 100 Continue\r\n\r\n"))
        co_return false;
    }
    if (head.body == framing::length) {
      if (head_size + head.content_length > in.capacity() - in.offset()) {
        ++stats_->bad_requests;
        co_await send_error(413, "content too large");
        co_return false;
      }
      read_phase body_phase = phase(body_deadline, stop);
      while (in.size() < head_size + head.content_length) {
        const auto r = co_await read_more(in, body_phase, stop);
        if (r == read_result::timeout) {
          ++stats_->timeouts;
          co_await send_error(408, "request body timeout");
          co_return false;
        }
        if (r != read_result::data)
          co_return false;
      }
      body_size = static_cast<std::size_t>(head.content_length);
      consumed = head_size + body_size;
    } else if (head.body == framing::chunked) {
      chunked_decoder dec;
      read_phase body_phase = phase(body_deadline, stop);
      std::size_t raw = head_size; // next undecoded byte
      std::size_t trailer = 0;     // trailer bytes kept after the body
      for (;;) {
        auto* base = reinterpret_cast<char*>(in.bytes().data());
        auto res = dec.feed({base + raw, in.size() - raw}, lim);
        // Move decoded bytes down to directly follow the previous decoded data, and
        // trailer bytes behind them (trailers only follow the last data).
        std::memmove(base + head_size + body_size, base + raw, res.produced);
        body_size += res.produced;
        if (res.trailer_size) {
          std::memmove(base + head_size + body_size + trailer, base + raw + res.trailer_from,
                       res.trailer_size);
          trailer += res.trailer_size;
        }
        raw += res.consumed;
        if (res.failed) {
          ++stats_->bad_requests;
          co_await send_error(dec.error().status, dec.error().reason);
          co_return false;
        }
        // Compact: drop the consumed raw bytes between what is kept and the rest.
        const std::size_t keep_from = head_size + body_size + trailer;
        const std::size_t rest = in.size() - raw;
        std::memmove(base + keep_from, base + raw, rest);
        in.trim_back(static_cast<std::uint32_t>(raw - keep_from));
        raw = keep_from;
        if (res.done)
          break;
        if (in.tailroom() == 0) {
          ++stats_->bad_requests;
          co_await send_error(413, "content too large");
          co_return false;
        }
        const auto r = co_await read_more(in, body_phase, stop);
        if (r == read_result::timeout) {
          ++stats_->timeouts;
          co_await send_error(408, "request body timeout");
          co_return false;
        }
        if (r != read_result::data)
          co_return false;
      }
      parse_error e;
      if (!parse_trailers(
              {reinterpret_cast<const char*>(in.bytes().data()) + head_size + body_size, trailer},
              lim, head, e)) {
        ++stats_->bad_requests;
        co_await send_error(e.status, e.reason);
        co_return false;
      }
      consumed = raw;
    }
    ++stats_->requests;

    // Handler and response. What the connection needs from the head is read first: a
    // detached buffer takes the head with it.
    vtr::lease out = resp_pool_->try_acquire(response::header_room);
    if (out.empty()) {
      co_await send_error(503, "no response buffer", &in); // the request is done with `in`
      co_return false;
    }
    const bool is_head = head.method == "HEAD";
    const bool keep_alive = head.keep_alive && !last_;
    response rs(out);
    detail::detach_state ds{&in, conn_pool_, head_size, body_size, consumed};
    {
      const request rq{head, in.bytes().subspan(head_size, body_size), &ds};
      (*h_)(rq, rs);
    }
    const bool keep = keep_alive && !rs.close;
    const std::uint64_t length = rs.body_size();
    const bool no_body = is_head || rs.empty_content();
    if (rs.forwarded_ || no_body)
      out.clear(out.headroom()); // fields describe the body that GET would send
    const bool bad_status = !rs.valid_status();
    if (bad_status || !write_head(out, rs, body_kind::length, length, keep)) {
      // A status outside 100 to 599, or fields that do not fit the head's room: say so
      // rather than drop the connection without a word. The response buffer goes back
      // first, for the error. One await for both: Clang places an elided callee frame
      // in the caller's frame per call site, and frames have size classes.
      ++(bad_status ? stats_->invalid_status : stats_->oversized_heads);
      rs.forwarded_.release();
      out = {};
      co_await send_error(500, bad_status ? "invalid response status" : "response head too large",
                          &in);
      co_return false;
    }
    if (rs.forwarded_ && !no_body && rs.forwarded_.size()) {
      // One send when the head fits in front of the forwarded body (its buffer's room
      // before the body: the request head it came with), or the body behind the head.
      vtr::lease body = std::move(rs.forwarded_.l_);
      bool ok = true;
      if (body.headroom() >= out.size()) {
        std::memcpy(body.prepend(out.size()).data(), out.bytes().data(), out.size());
        out = {};
        ok = co_await send(std::move(body), last_write(keep));
      } else if (out.tailroom() >= body.size()) {
        std::memcpy(out.append(body.size()).data(), body.bytes().data(), body.size());
        body = {};
        ok = co_await send(std::move(out), last_write(keep));
      } else {
        ok = co_await send(std::move(out)) && co_await send(std::move(body), last_write(keep));
      }
      rs.forwarded_.release();
      if (!ok)
        co_return false;
    } else if (!co_await send(std::move(out), last_write(keep))) {
      rs.forwarded_.release();
      co_return false;
    }
    rs.forwarded_.release();

    // Keep pipelined bytes, drop this request's (a detached buffer already left only them).
    if (!ds.detached) {
      const std::size_t rest = in.size() - consumed;
      if (rest)
        std::memmove(in.bytes().data(), in.bytes().data() + consumed, rest);
      in.trim_back(static_cast<std::uint32_t>(consumed));
    }
    co_return keep;
  }

  vtr::task<bool> stream_request(vtr::lease& in, std::size_t head_size, request_head& head,
                                 io::cancel_token stop) {
    ++stats_->requests;
    ++stats_->streamed;
    body_reader body(this, &in, head_size, &head, t_->now() + cfg_->body_timeout, stop);
    response_stream out(this, head.method == "HEAD", head.version_minor == 0);
    out.keep_ = head.keep_alive && !last_;
    co_await h_->stream(head, body, out);
    if (out.invalid_status_ || out.head_failed_) { // one await site (see buffered requests)
      ++(out.invalid_status_ ? stats_->invalid_status : stats_->oversized_heads);
      co_await send_error(500, out.invalid_status_ ? "invalid response status"
                                                   : "response head too large");
      co_return false;
    }
    // The handler may stop reading early: the rest of the body is read and discarded so the
    // next request can be found, unless the client still waits for 100 Continue (then it
    // never sent the body and the connection closes). A failed body is answered here if
    // the response has not started.
    bool keep = !out.failed_;
    if (body.error_) {
      keep = false;
      if (body.status_ && !out.started()) {
        ++stats_->bad_requests;
        co_await send_error(body.status_, body.why_);
        co_return false;
      }
    } else if (!body.done()) {
      if (head.expect_continue && !body.continued_ && in.size() == head_size) {
        keep = false;
      } else {
        body.continued_ = true;
        for (;;) {
          auto piece = co_await body.read();
          if (!piece) {
            keep = false;
            break;
          }
          if (piece->empty())
            break;
        }
      }
    }
    if (!keep)
      out.keep_ = false; // said in the head when it has not gone out yet
    if (!out.finished_)
      keep &= co_await out.finish();
    keep &= out.keep();
    if (!keep)
      co_return false;
    body.compact(); // only the pipelined rest remains behind the head and trailers
    const std::size_t used = body.raw_;
    const std::size_t rest = in.size() - used;
    if (rest)
      std::memmove(in.bytes().data(), in.bytes().data() + used, rest);
    in.trim_back(static_cast<std::uint32_t>(used));
    co_return true;
  }

  // Prepends the status line and fields to the body in `out`.
  bool write_head(vtr::lease& out, const response_fields& rs, body_kind kind, std::uint64_t length,
                  bool keep) const noexcept {
    // Built on the stack and copied in front of the body: writing straight into the
    // headroom needs the length first, and a counting pass measured no faster than the
    // copy (http README, Benchmarks).
    char h[response::header_room];
    const std::size_t n = format_head_into(h, rs, kind, length, keep);
    if (n > sizeof h || n > out.headroom())
      return false;
    std::memcpy(out.prepend(static_cast<std::uint32_t>(n)).data(), h, n);
    return true;
  }

  // Formats the head into `h`; returns its size, larger than the buffer when it did not
  // fit (then `h` holds only a prefix).
  std::size_t format_head_into(char (&h)[response::header_room], const response_fields& rs,
                               body_kind kind, std::uint64_t length, bool keep) const noexcept {
    constexpr bool dated = requires {
      { h_->unix_time() } -> std::convertible_to<std::int64_t>;
    };
    char date[29];
    if constexpr (dated)
      format_http_date(h_->unix_time(), date);
    std::size_t n = 0;
    format_head(
        [&](std::string_view s) {
          if (!s.empty() && n + s.size() <= sizeof h) // an empty piece may have no data
            std::memcpy(h + n, s.data(), s.size());
          n += s.size();
        },
        rs, kind, length, keep, dated ? std::string_view(date, sizeof date) : std::string_view{});
    return n;
  }

  // A prepared set's field lines; for a response without content, without Content-Type
  // (a set prepared for any status may hold one).
  template <class Put>
  static void put_prepared_fields(Put& put, std::string_view lines, bool no_content) noexcept {
    if (!no_content) {
      put(lines);
      return;
    }
    while (!lines.empty()) {
      const std::size_t end = lines.find("\r\n");
      const std::string_view l = lines.substr(0, end + 2);
      if (!(l.size() > 13 && iequal(l.substr(0, 13), "Content-Type:")))
        put(l);
      lines.remove_prefix(l.size());
    }
  }

  // The status line and fields of a response head, as pieces handed to `put`. `date` is
  // the formatted Date value, or empty for none.
  template <class Put>
  void format_head(Put&& put, const response_fields& rs, body_kind kind, std::uint64_t length,
                   bool keep, std::string_view date) const noexcept {
    auto put_num = [&](std::uint64_t v) {
      char d[20];
      int k = 20;
      do
        d[--k] = static_cast<char>('0' + v % 10);
      while (v /= 10);
      put(std::string_view(d + k, static_cast<std::size_t>(20 - k)));
    };
    const prepared_view& p = rs.prepared_;
    // A prepared response's image starts with its status line: used as it is while the
    // status is still the one it was prepared with.
    const std::size_t line = p.status != 0 ? detail::status_line_size(p.status) : 0;
    if (p.status != 0 && p.status == rs.status) {
      put(p.image);
    } else {
      put("HTTP/1.1 ");
      put_num(rs.status);
      put(" ");
      put(reason_phrase(rs.status));
      put("\r\n");
      put_prepared_fields(put, p.image.substr(line), rs.without_content());
    }
    if (!p.has(has_server)) {
      put("Server: ");
      put(cfg_->server_name);
      put("\r\n");
    }
    if (!date.empty()) {
      put("Date: ");
      put(date);
      put("\r\n");
    }
    // 1xx, 204 and 304 have no content to describe (RFC 9110 15.4.5: a 304 carries only the
    // listed metadata), so no Content-Type either.
    if (!rs.without_content() && !p.has(has_content_type)) {
      put("Content-Type: ");
      put(rs.content_type);
      put("\r\n");
    }
    if (rs.without_content()) {
      // no framing fields
    } else if (rs.status == 205) {
      put("Content-Length: 0\r\n");
    } else if (kind == body_kind::length) {
      put("Content-Length: ");
      put_num(length);
      put("\r\n");
    } else if (kind == body_kind::chunked) {
      put("Transfer-Encoding: chunked\r\n");
    }
    for (unsigned i = 0; i < rs.extra_count_; ++i) {
      put(rs.extra_[i].name);
      put(": ");
      put(rs.extra_[i].value);
      put("\r\n");
    }
    if (!keep)
      put("Connection: close\r\n");
    put("\r\n");
  }

  // `o`: flush_and_shutdown_write on a connection's last send, so the stream can send its
  // close with the data (TCP: the FIN on the last segment; decision 0027).
  vtr::task<bool> send(vtr::lease l, io::write_option o = io::write_option::none) {
    // Ended by the server's stop as well as by the write deadline: a send to a peer that
    // does not read would otherwise hold shutdown for write_timeout.
    io::linked_cancel_source src(stop_);
    typename Timers::deadline dl(*t_, src.source(), t_->now() + cfg_->write_timeout);
    if (!dl.active()) { // a send without its deadline could be held by a peer that never reads
      ++stats_->timer_failures;
      co_return false;
    }
    // The response buffer is not needed afterwards: hand it over where the stream can
    // send it without copying (io::owned_write_stream).
    auto c = co_await io::send_owned({cfg_->frames}, *s_, std::move(l), src.token(), o);
    co_return c.status.has_value();
  }
  // Borrowed bytes: sent from the caller's memory, which must stay valid until this
  // returns (the stream copies them, or sends them before completing).
  vtr::task<bool> send_borrowed(std::span<const std::byte> data,
                                io::write_option o = io::write_option::none) {
    io::linked_cancel_source src(stop_);
    typename Timers::deadline dl(*t_, src.source(), t_->now() + cfg_->write_timeout);
    if (!dl.active()) {
      ++stats_->timer_failures;
      co_return false;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): only read from
    auto l = vtr::lease::borrow({const_cast<std::byte*>(data.data()), data.size()});
    l.commit(static_cast<std::uint32_t>(data.size()));
    auto c = co_await io::write_all({cfg_->frames}, *s_, std::move(l), src.token(), o);
    co_return c.status.has_value();
  }
  // A gather table (io::gather) in `g`, whose borrowed ranges stay valid until this
  // returns: one write where the stream has write_gather.
  vtr::task<bool> send_gather(vtr::lease g, io::write_option o = io::write_option::none) {
    io::linked_cancel_source src(stop_);
    typename Timers::deadline dl(*t_, src.source(), t_->now() + cfg_->write_timeout);
    if (!dl.active()) {
      ++stats_->timer_failures;
      co_return false;
    }
    auto c = co_await io::write_all_gather({cfg_->frames}, *s_, std::move(g), src.token(), o);
    co_return c.status.has_value();
  }
  static constexpr io::write_option last_write(bool keep) noexcept {
    return keep ? io::write_option::none : io::write_option::flush_and_shutdown_write;
  }

  vtr::task<bool> send_raw(std::string_view s) {
    vtr::lease l = resp_pool_->try_acquire();
    if (l.empty() || l.tailroom() < s.size())
      co_return false;
    std::memcpy(l.append(static_cast<std::uint32_t>(s.size())).data(), s.data(), s.size());
    co_return co_await send(std::move(l));
  }

  // `fallback`, if given, is used when the response pool is empty: a buffer the closing
  // connection no longer needs (its input).
  vtr::task<void> send_error(std::uint16_t status, const char* why,
                             vtr::lease* fallback = nullptr) {
    vtr::lease out = resp_pool_->try_acquire(response::header_room);
    if (out.empty() && fallback != nullptr && fallback->capacity() > response::header_room) {
      out = std::move(*fallback);
      out.clear(response::header_room);
    }
    if (out.empty())
      co_return;
    response rs(out);
    rs.status = status;
    rs.write(why);
    rs.write("\n");
    if (write_head(out, rs, body_kind::length, out.size(), false))
      (void)co_await send(std::move(out), last_write(false)); // the connection closes next
  }

  // Graceful close: FIN, then discard input until EOF or the linger time, so unread input
  // does not turn the close into a reset. The connection's own buffer is reused for the
  // discarding: a lingering connection holding a second one emptied the pool under churn
  // (wrk reconnecting every max_requests_per_connection), and new connections were then
  // turned away. Without a buffer (it went into an error response), any free one serves.
  vtr::task<void> finish(vtr::lease& scratch, io::cancel_token stop) {
    (void)s_->shutdown_write();
    const time::instant until = t_->now() + cfg_->linger;
    if (scratch.empty())
      scratch = conn_pool_->try_acquire();
    if (scratch.empty())
      scratch = resp_pool_->try_acquire();
    read_phase linger = phase(until, stop);
    while (!scratch.empty() && t_->now() < until && !stop.requested()) {
      scratch.clear();
      const auto r = co_await read_more(scratch, linger, stop);
      if (r != read_result::data)
        break;
    }
    s_->close();
  }

  Stream* s_;
  Timers* t_;
  buffer_pool* conn_pool_;
  buffer_pool* resp_pool_;
  Handler* h_;
  const server_config* cfg_;
  server_stats* stats_;
  bool last_ = false;       // the request being served is the connection's last
  io::cancel_token stop_{}; // run()'s, for the sends
};

// Serves one accepted stream to completion.
template <io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_connection(Stream s, Timers& t, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop) {
  connection<Stream, Timers, Handler> c(s, t, conn_pool, resp_pool, h, cfg, stats);
  co_await c.run(stop);
}

// Accept loop. `Spawner` starts a task without awaiting it (exec::task_scope, the executor).
// At most `max_connections` are served at once; a further connection gets a 503 (with
// Retry-After: 1) and is closed.
// `stats` must outlive every connection task (it counts them).
template <class Spawner>
concept spawner = requires(Spawner& s, vtr::task<void> t) { s.spawn(std::move(t)); };

template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop) {
  struct counted {
    // The connection lives in this frame, which comes from `cfg.frames` like the rest.
    static vtr::task<void> run(vtr::use_frames, typename Listener::stream_type s, Timers& t,
                               buffer_pool& cp, buffer_pool& rp, Handler& h,
                               const server_config& cfg, server_stats& st, io::cancel_token stop) {
      {
        connection<typename Listener::stream_type, Timers, Handler> c(s, t, cp, rp, h, cfg, st);
        co_await c.run(stop);
      }
      --st.active;
    }
    // A rejected connection's graceful close (server_config::lingering_rejections): the
    // 503, FIN, then input discarded into the reply's own buffer until the client's FIN,
    // an error or the deadline.
    static vtr::task<void> reject(vtr::use_frames, typename Listener::stream_type s, Timers& t,
                                  vtr::lease reply, const server_config& cfg, server_stats& st,
                                  io::cancel_token stop) {
      {
        io::linked_cancel_source src(stop);
        typename Timers::deadline dl(t, src.source(), t.now() + cfg.reject_timeout + cfg.linger);
        if (!dl.active())
          ++st.timer_failures; // nothing waits without a bound: close at once
        else {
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
        }
        s.close();
      }
      --st.rejecting;
    }
  };
  while (!stop.requested()) {
    auto s = co_await l.accept(stop);
    if (!s) {
      const auto action = io::after_failed_accept(s.error());
      if (action == io::accept_action::stop)
        co_return;
      ++stats.accept_errors;
      if (action == io::accept_action::back_off &&
          !co_await io::pause_until(t, t.now() + cfg.accept_backoff, stop))
        ++stats.timer_failures;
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
          sp.spawn(
              counted::reject({cfg.frames}, std::move(*s), t, std::move(reply), cfg, stats, stop));
          continue;
        }
        io::cancel_source src;
        typename Timers::deadline dl(t, src, t.now() + cfg.reject_timeout);
        if (dl.active())
          (void)co_await s->write(std::move(reply), src.token());
        else
          ++stats.timer_failures;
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
    sp.spawn(
        counted::run({cfg.frames}, std::move(*s), t, conn_pool, resp_pool, h, cfg, stats, stop));
  }
}

} // namespace vtr::http
