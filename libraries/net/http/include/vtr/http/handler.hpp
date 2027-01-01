// What a server's handler is given and may be: the buffered request and response, the body
// it may pull, the request buffer it may keep (against a budget), and the concepts that say
// which kind a handler is. server.hpp's header comment has the kinds and what each is
// promised; it includes this header, and http2's server serves the same handlers.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/prepared.hpp>
#include <vtr/http/response_more.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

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
// until destroyed. bytes() is the body. The head the handler saw is not kept with it: its
// bytes are in the request's arena (request::take_arena).
class retained {
public:
  using for_one_core = void; // its buffer is of a pool of the server's core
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
  // framing; nothing when the peer went away): the reader's comment says which. `canceled` is
  // the server's stop and no such error: the handler may still answer, and one that writes
  // nothing then is not answered for.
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
// What a request needs to give its buffer away (filled by the connection), the body
// stream of a pulling handler's request with a body (nullptr otherwise), and whether a
// peer watch has a read outstanding in the buffer.
struct detach_state {
  vtr::lease* in;
  buffer_pool* pool;
  std::size_t body_from, body_size, consumed;
  bool detached = false;
  body_stream* stream = nullptr;
  bool gathered = false;          // the body is in the request's arena, not in `in`: not detached
  const bool* watching = nullptr; // the connection's peer watch, if any
};
// A sent reply's teardown (http::connection's): gives back what `more` holds and releases
// `refund`'s buffer and charge. One out-of-line copy for every send loop (src/response.cpp).
[[gnu::noinline]] void end_reply(response_more& more, retained& refund) noexcept;
} // namespace detail

// The request as a buffered handler sees it: the head (its bytes and field entries in the
// request's arena) and the complete body (borrowed from the connection buffer, or in the
// request's arena when it was too long for that buffer), for the duration of the handler
// call. To keep them longer, take_arena() and detach().
class request {
public:
  using for_one_core = void; // the server's, as its arena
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
  // both asserted). A body in the connection buffer stays there (detach() keeps it); one
  // gathered into the request's arena goes into `into` with the head. The request's arena
  // is left empty, and what is allocated from it afterwards goes back when
  // the request ends. A handler gives the request's blocks away only this way, never by
  // releasing or adopting arena() itself.
  void take_arena(alloc::arena& into) const noexcept {
    into.adopt(*arena_);
    if (taken_ != nullptr)
      *taken_ = true;
  }
  // Whether that has happened: `head` is then the taker's, who may have let it go.
  [[nodiscard]] bool arena_taken() const noexcept { return taken_ != nullptr && *taken_; }
  // This request with its arena in `holder` instead, which must outlive the returned
  // request: its arena() is `holder`, and its take_arena() takes from it (the head stays in
  // the request's arena, so that take is not the server's to see).
  [[nodiscard]] request with_arena(alloc::arena& holder) const noexcept {
    return request(head, body, d_, holder, stop_);
  }
  // The server's stop for this connection: requested when the server stops, and for an
  // awaited or mixed handler's request when the peer drops while the handler runs (its end
  // of stream or a reset; connection::watch_peer), a body included. An awaited handler
  // passes it to what it awaits, so neither waits out the handler's own deadlines (a
  // buffered handler, which never suspends, has no use for it).
  [[nodiscard]] io::cancel_token stop() const noexcept { return stop_; }

  // Takes the connection buffer so the body outlives the call without a copy. The head
  // stays in the request's arena (take_arena controls its separate lifetime). Charged to
  // `budget`; the connection takes a fresh buffer. Empty (and `budget.refused`
  // counted) when the budget or the pool cannot cover it, when already detached, while
  // the connection reads its buffer to watch for the peer's drop, or when the body was too
  // long for the connection buffer and was gathered into the request's arena (take_arena
  // keeps that body, with the head).
  [[nodiscard]] retained detach(retention_budget& budget) const noexcept {
    retained kept;
    if (!d_ || d_->detached || d_->gathered || d_->in->empty() ||
        (d_->watching != nullptr && *d_->watching)) {
      ++budget.refused;
      return kept;
    }
    const std::uint32_t cap = d_->in->capacity();
    if (budget.limit - budget.used < cap) {
      ++budget.refused;
      return kept;
    }
    vtr::lease fresh = d_->pool->try_acquire();
    const std::size_t rest = d_->in->size() - d_->consumed;
    if (fresh.empty() || fresh.tailroom() < rest) {
      ++budget.refused;
      return kept;
    }
    if (rest)
      std::memcpy(fresh.append(static_cast<std::uint32_t>(rest)).data(),
                  d_->in->bytes().data() + d_->consumed, rest);
    kept.l_ = std::move(*d_->in);
    kept.l_.set_region(static_cast<std::uint32_t>(kept.l_.offset() + d_->body_from),
                       static_cast<std::uint32_t>(d_->body_size));
    *d_->in = std::move(fresh);
    d_->detached = true;
    kept.b_ = &budget;
    kept.charged_ = cap;
    budget.used += cap;
    if (budget.used > budget.peak)
      budget.peak = budget.used;
    ++budget.detached;
    return kept;
  }

private:
  detail::detach_state* d_;
  alloc::arena* arena_; // never null
  bool* taken_;         // set by take_arena(); null: no one asks
  io::cancel_token stop_;
};

// Status, content type and extra fields of a response, shared by both handler kinds. Moved,
// not copied: what it holds past its inline fields (response_more) has one owner.
class response_fields {
public:
  using for_one_core = void; // the server's, which writes it
  // Added fields held in the object itself: a fast-path size, not a limit. Past it, every
  // added field is in the response's response_more (decision 0124 item 1).
  static constexpr unsigned inline_fields = 8;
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
  // recipient read the body differently (response splitting). There is no count limit: past
  // inline_fields the list moves to the response's memory, and false then also means that
  // memory refused (a response made without any refuses there).
  bool add_field(std::string_view name, std::string_view value) noexcept {
    if (!valid_field(name, value) || detail::owned_by_connection(name, prepared_for::response, 0))
      return false;
    if (extra_count_ < inline_fields) [[likely]] {
      extra_[extra_count_++] = {name, value};
      return true;
    }
    return add_more({name, value});
  }
  // Drops the fields add_field added (for a handler that gives up on a response before
  // its head went out, and answers with an error instead).
  void clear_fields() noexcept {
    extra_count_ = 0;
    more_.clear(response_more::list::fields);
  }
  // The fields add_field added, in order: valid until the next add_field or clear_fields.
  [[nodiscard]] std::span<const field> added() const noexcept {
    if (extra_count_ <= inline_fields) [[likely]]
      return {extra_, extra_count_};
    return more_.fields(response_more::list::fields);
  }
  // What the response holds past its buffer and inline fields. For the servers, which
  // send it.
  [[nodiscard]] response_more& more() noexcept { return more_; }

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
  response_fields() noexcept = default;
  // A response that grows into `buffers` and `memory` (response_more's), which must outlive it.
  response_fields(vtr::buffer_pool* buffers, alloc::arena_memory* memory) noexcept
      : more_(buffers, memory) {}
  // Back to a new response's status, type and fields; what more_ held goes back (its pool and
  // memory stay).
  void reset_fields() noexcept {
    status = 200;
    content_type = default_content_type();
    close = false;
    extra_count_ = 0;
    prepared_ = {};
    more_.reset();
  }
  // add_field past inline_fields (src/response.cpp).
  [[gnu::noinline, gnu::cold]] bool add_more(field f) noexcept;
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
  field extra_[inline_fields]{};  // the first fields added, while there are at most inline_fields
  std::uint32_t extra_count_ = 0; // fields added; past inline_fields all are in more_
  prepared_view prepared_{};
  response_more more_; // the fields past inline_fields, a buffered body's further buffers
};

// A buffered response: a body written into the response buffer and, past it, further
// buffers (response_more), or forwarded.
class response : public response_fields {
public:
  // The room a response buffer keeps in front of the body for the head: a fast-path size,
  // not a limit (a longer head goes out in buffers of its own, before the body).
  static constexpr std::uint32_t header_room = 512;

  // `buf` is the response buffer (header_room in front); `more_buffers` and `memory`, when
  // given, are where the body past `buf` and the fields past inline_fields go (they must
  // outlive the response). Without them the body is bounded by `buf` and the fields by
  // inline_fields, as a response a test or a fuzz target builds alone.
  explicit response(vtr::lease& buf, vtr::buffer_pool* more_buffers = nullptr,
                    alloc::arena_memory* memory = nullptr) noexcept
      : response_fields(more_buffers, memory), buf_(&buf) {}

  // Appends body bytes, into the response buffer and then into further buffers; false (and
  // nothing appended) when the body was forwarded or no further buffer was to be had.
  bool write(std::string_view s) noexcept {
    if (forwarded_ || s.size() > buf_->tailroom()) [[unlikely]]
      return write_more(s);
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
    if (!forwarded_) {
      buf_->clear(buf_->headroom());
      more_.clear(response_more::part::body);
    }
  }
  // For what writes a whole body in steps while other code can do the same (a page, and the
  // error page of a function that it calls): drops the body, a forwarded one too, and gives
  // the caller its turn. Whose turn is not the last any more writes nothing and drops nothing.
  [[nodiscard]] std::uint32_t begin_body() noexcept {
    forwarded_ = {};
    clear_body();
    return ++body_turn_;
  }
  [[nodiscard]] std::uint32_t body_turn() const noexcept { return body_turn_; }
  // Sends a retained buffer as the whole body, without copying it (anything written
  // before is discarded). The budget is refunded once it has been sent.
  void forward(retained r) noexcept {
    buf_->clear(buf_->headroom());
    more_.clear(response_more::part::body);
    forwarded_ = std::move(r);
  }
  [[nodiscard]] std::uint64_t body_size() const noexcept {
    return forwarded_ ? forwarded_.size() : buf_->size() + more_.size(response_more::part::body);
  }
  // For another protocol's connection (HTTP/2): the forwarded body, taken out to be sent
  // after the handler returns (empty when the body was written into the buffer).
  retained take_forwarded() noexcept { return std::move(forwarded_); }

private:
  template <io::byte_stream, io::timer_service, class, class>
  friend class connection;
  // write() past the response buffer, or after a forward (src/response.cpp).
  [[gnu::noinline, gnu::cold]] bool write_more(std::string_view s) noexcept;
  vtr::lease* buf_;
  retained forwarded_;
  std::uint32_t body_turn_ = 0; // of who began the body last
};

template <class H>
concept handler = requires(H& h, const request& rq, response& rs) { h(rq, rs); };

// A handler that writes the body of what an HTTP/1.1 server refuses itself (server.hpp's header
// comment): `refusal_response(head, why, rs) noexcept`, given the status in `rs`, which it may
// change to another of 400 to 599, the server's own text, and the request's head, null for a
// request that could not be read or was not: one is asked also for a connection that found no
// room. What it writes past the one buffer of `rs` is refused (write says so); with no body from
// it the server writes `why`. A compile-time choice, as the others.
template <class H>
concept refusing_handler =
    requires(H& h, const request_head* head, std::string_view why, response& rs) {
      { h.refusal_response(head, why, rs) } noexcept;
    };
// How long a server of HTTP/1.1 waits for a request with its buffer, unless there is a reason for
// another time (resting_handler).
inline constexpr time::duration default_quiet = time::seconds(1);
// A handler whose connections give their buffer back while nobody asks anything:
// `quiet_after() noexcept` is how long a connection waits for a request with its buffer. After that
// it waits with 256 bytes of its own, until server_config::idle_timeout, and takes a buffer when
// something comes. Zero, or a time that isn't shorter than the idle time, is never. For servers
// with very many connections, most of which are quiet; the price is a read more for the first
// request after a pause. A compile-time choice, as the others: a handler without it costs nothing.
//
// The program panics when the pool has no buffer then: that is memory run out. So the server's pool
// of connection buffers grows, or has one for each connection that max_connections lets in.
template <class H>
concept resting_handler = requires(const H& h) {
  { h.quiet_after() } noexcept -> std::same_as<time::duration>;
};
// A stream that holds memory of its own, for such connections (tls::stream with a hook for it).
// `can_rest()`: whether it could do without that memory now, if a read that waits were not there.
// It is asked when the quiet time is over; a connection that isn't to rest keeps its buffer, and
// its read, until the idle time is over. `rest()`, when no read is under way: gives the memory
// back, unless it is needed again by then. The next bytes that come take it again.
template <class S>
concept resting_stream = requires(S& s, const S& asked) {
  { asked.can_rest() } noexcept -> std::same_as<bool>;
  { s.rest() } noexcept;
};
namespace detail {
// Whether a refusal may have this status.
constexpr bool refuses(std::uint16_t status) noexcept { return status >= 400 && status <= 599; }
// Whether the bytes of a request that cannot be read begin one for HEAD, whose answer has no
// content. Empty lines may stand before it (RFC 9112 2.2). In src/response.cpp.
[[nodiscard]] bool asks_for_head(std::string_view unread) noexcept;
} // namespace detail

// What an awaited handler's call operator returns: an awaiter (await_ready, await_suspend,
// await_resume) or a type with a member operator co_await, whose result is discarded.
template <class R>
concept awaited_result =
    requires(R r) { r.await_ready(); } || requires(R r) { std::move(r).operator co_await(); };

} // namespace vtr::http
