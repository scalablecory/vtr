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
//   - buffered: `void operator()(const request&, response&)`. The whole body, up to
//     limits.max_body, is in the connection buffer behind the head, or, when it does not fit
//     there, gathered into the request's arena (decision 0124 item 1; refused memory is
//     503). The response is built in a response buffer and, past it, in further response
//     buffers (response_more, the response's own: not the request's arena, which the handler
//     may take), sent in order after it; so are a head longer than the buffer's headroom and
//     the fields past inline_fields. The handler may detach the request buffer against a
//     retention budget and forward it as the response body without a copy (not a gathered
//     body, which take_arena keeps instead).
//   - buffered and awaited (decision 0102): `operator()(const request&, response&)`
//     returns an awaitable (awaited_result below), which the connection awaits from one
//     call site before it sends anything: the request as the buffered kind has it, the response
//     buffered in the response buffer until the awaitable completes, then sent as the
//     buffered kind's. The request and the response live in the connection's frame until
//     then. The awaitable is held there as a named object, so an elidable task type
//     (`vtr::task`) is not placed in the connection's frame (`web::router` returns one
//     whose handler frames live in the request's arena). While it waits, the request is
//     watched for the peer's drop (request::stop(), connection::watch_peer), body or not.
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
// response_stream::stop() is requested when the server stops or when the peer closes or
// resets while the handler streams (the same watch as an awaited request's), a body
// included.
// A handler with a `unix_time()` member (seconds since 1970 from a wall clock, as
// std::int64_t, or as std::optional<std::int64_t> empty while the clock is not set:
// `dated_handler`, parser.hpp) gets a Date field on every response it has a time for (RFC
// 9110 6.6.1); without one, Date is omitted, as the RFC requires of a server without a
// clock.
//
// A handler may throw anything (decision 0096 item 19, the server's conversion boundary). The
// server catches it where it calls or awaits the handler, counts it
// (server_stats::handler_failures), calls the handler's
// `void on_failure(const request_head&, const std::exception*) noexcept` if it has one (nullptr for
// a type not derived from std::exception; an empty head when the handler took the request's arena,
// whose bytes the head's views name), and after the catch: before the response head went out,
// discards the response and answers `500` with an empty body (what() never reaches the client), the
// connection kept by the usual rules; after it, closes the connection: the last chunk or the rest
// of the length is missing. Where only the close ends the body (HTTP/1.0 without a length), it
// aborts the stream (io::abortable_stream; closed otherwise), up to server_config::linger later
// when a whole answer went before. So the client never takes the truncated body for a whole one. A
// handler of any kind
// may answer its own failures instead of the bare 500 (decision 0105): a member
// `void failure_response(const request_head&, const std::exception*, response&) noexcept` is called
// inside the catch, after on_failure, with the response emptied to a 500, and what it writes and
// sets goes out as any response does (web's error handlers). It must not throw or suspend, and is
// called for a failure only before the head went out. A streaming handler's answer is written into
// a buffered response (a response buffer taken after what the handler buffered went back) and sent
// with a Content-Length in place of the stream's; with no buffer to be had, or a body it forwards
// (response::forward), the answer is the bare 500. The request's arena is given back only after the
// catch (item 21). A request the parser refuses is a value, not a throw (item 4.3: a client sends
// one per request, so a throw would let it choose how often the server pays for one).
//
// What the server refuses itself (400 to 505, before the handler, or for want of a buffer or of
// room for a connection) has a line of text for its body, and a handler with a
// refusal_response (refusing_handler, handler.hpp) writes that body in its place.
//
// A handler with `quiet_after()` (resting_handler, handler.hpp) has connections that give their
// buffer back while nobody asks anything.
//
// A stream with a `void no_more_requests() noexcept` is told when the connection begins to close,
// unless it is reset at once: what is read from it after that is discarded, and is no request. For
// a wrapper that counts requests or ends idle reads (web-server's).
//
// What a handler is given (request, response, body_stream, retained) and the concepts of the kinds
// are in handler.hpp, included here. The connection's parts are defined in detail headers included
// at the end: the request head and the buffered and streamed requests (detail/server_head.hpp), the
// streaming request body (detail/server_body.hpp), and the response, its sends and the graceful
// close (detail/server_response.hpp).
#pragma once

#include <algorithm>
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
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/detail/lent_room.hpp>
#include <vtr/http/detail/server_ending.hpp>
#include <vtr/http/handler.hpp> // IWYU pragma: export
#include <vtr/http/parser.hpp>
#include <vtr/http/peer.hpp>
#include <vtr/http/prepared.hpp>
#include <vtr/http/room.hpp>
#include <vtr/http/server_config.hpp>
#include <vtr/io/accept_loop.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http {

namespace detail {
// A handler's answer as a task, for an awaiter that isn't one. Not a connection's member, so that
// servers over several kinds of stream have one of it.
template <class Frames, class Answer>
vtr::task<void> wait_for(std::allocator_arg_t, Frames&, Answer& answer) {
  co_await std::move(answer);
}
} // namespace detail

inline vtr::lease busy_reply(vtr::lease reply) noexcept; // below, with the accept loop's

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
class connection : io::cancel_registration { // on the stop, while run() runs (send_limit)
  static_assert(vtr::frame_allocator_source<Frames>);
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
        cfg_(&cfg), stats_(&stats), frames_(frames), arena_(memory) {}
  connection(const connection&) = delete;
  connection& operator=(const connection&) = delete;
  // An answer that is cut where the client couldn't tell ends with a reset, whatever ended run(): a
  // refused frame throws out of it. A stream that can't send one closes.
  ~connection() {
    if constexpr (streaming || mixed) { // (the others' answers have a length)
      if (!ending_.cut())
        return;
      if constexpr (io::abortable_stream<Stream>)
        s_->abort();
      else
        s_->close();
    }
  }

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
    stop.register_callback(*this, &send_limit::stopped);
    vtr::lease in = conn_pool_->try_acquire();
    [[maybe_unused]] own_room room(frames_.get(), in);
    if constexpr (lends_room)
      room_ = &room;
    // No read of the watch outlives `in` and `room`: where the end of this task leaves one under
    // way, it is given up before them, and `room` leaves `in` to the system.
    [[maybe_unused]] std::conditional_t<watches_peer, no_watch_left, lends_nothing> watched(this);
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
      for (std::uint32_t left = cfg_->max_requests_per_connection; left > 0 && !stop.requested();
           left -= left != no_limit ? 1u : 0u) {
        // The last request this connection may carry is answered with Connection: close
        // (RFC 9112 9.6), so the client does not send another into the closing connection.
        last_ = left == 1;
        bool keep = false;
        if constexpr (watches_peer) {
          try {
            keep = co_await one_request(std::allocator_arg, frames, in, stop);
          } catch (...) { // a refused frame, as a rule: the read is ended first (below)
            watched.fails();
            break;
          }
        } else {
          keep = co_await one_request(std::allocator_arg, frames, in, stop);
        }
        // A handler that asks is told each response is written whole (an event log ends
        // the request when the transport has sent those bytes); others pay nothing.
        if constexpr (requires(Handler& h) { h.response_written(); })
          h_->response_written();
        if (!keep)
          break;
        if constexpr (streaming || mixed)
          ending_.answered();
      }
    }
    // One call site (see `failure`).
    if constexpr (watches_peer) {
      if (!watched.failed) {
        try {
          co_await finish(in, stop);
        } catch (...) {
          watched.fails();
        }
      }
      if (watched.failed) [[unlikely]] {
        // A stream may allow nobody to give up a read of it that waits (an exchange stream
        // panics). So the read ends first, which takes no frame, and then the throw goes on.
        co_await read_ended_too{{watch_.peer}};
        watched.goes_on();
      }
    } else {
      co_await finish(in, stop);
    }
    this->unregister();
  }

  // --- streaming (detail/server_body.hpp, detail/server_response.hpp) -----------------

  class read_phase;      // one deadline for every read of a phase
  class body_reader;     // the request body a streaming handler pulls
  class response_stream; // the response a streaming handler writes
  class room_response;   // the same with rooms (room.hpp, detail/server_rooms.hpp)
  // Whether the handler takes rooms, and what it writes to.
  static constexpr bool roomy = room_handler<Handler, body_reader>;
  using streamed_response = std::conditional_t<roomy, room_response, response_stream>;

private:
  class send_limit; // how long one send may take (detail/server_response.hpp)
  class under_way;  // that one is under way
  enum class read_result : std::uint8_t { data, eof, timeout, failed };

  static constexpr bool has_stream =
      requires(Handler& h, const request_head& hd, body_reader& b, streamed_response& w) {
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
  // Whether the connection watches the peer while the handler runs (awaited and mixed
  // handlers; a streaming-only handler has no stop token for the peer's drop).
  static constexpr bool watches_peer = awaited || mixed;
  // Whether a read may fill the connection's buffer behind a request that a handler has
  // (detail/lent_room.hpp): the watch's, or the body's reader's. Or one into the small room.
  static constexpr bool rests = resting_handler<Handler>;
  static constexpr bool lends_room = watches_peer || has_stream || rests;
  // A quiet connection reads into so many bytes: more than most first records and lines of a
  // request, and nothing beside what a connection holds besides.
  static constexpr std::size_t small_room = rests ? 256 : 0;
  struct lends_nothing {
    template <class... Args>
    explicit lends_nothing(Args&&...) noexcept {}
  };
  using own_room =
      std::conditional_t<lends_room, detail::lent_room<Frames, small_room>, lends_nothing>;
  // The handler answers its own failures (failure_response, decision 0105).
  static constexpr bool answers_failures =
      requires(Handler& h, const request_head& hd, const std::exception* e, response& rs) {
        h.failure_response(hd, e, rs);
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
    // The body when it was gathered into the request's arena (longer than `in` holds behind
    // the head: gather_length, spill_chunks); null when it is in `in` behind the head.
    std::byte* gathered = nullptr;
    [[no_unique_address]] std::conditional_t<pulling, pulled_body, not_pulled> pulled{};
  };
  // Whether `b` is a pulling handler's request with a body, which `in` holds the rest of.
  static constexpr bool unread(const body_read& b) noexcept {
    if constexpr (pulling)
      return b.pulled.stream != nullptr;
    else
      return false;
  }
  // What `in` holds of a pulling or streaming request's body without consuming it: the
  // body is not all there yet, is all there with nothing after it, or is all there with
  // bytes after it (a pipelined request).
  enum class body_buffered : std::uint8_t { incomplete, complete, more };
  // How a peer watch ended: still watching, the peer ended its stream, or a read failed.
  enum class peer_loss : std::uint8_t { none, eof, failed };
  // The peer watch of one request (detail/server_watch.hpp's watch_peer): one read of `in`'s
  // spare room at a time, by either the watch or the request's body reader, never both.
  // `reader` is the request's body reader when it has one (a mixed request, or a pulling
  // request); the watch reads body bytes into `in` for it (not steals them), keeps
  // watching while the body is incomplete, and ends without a loss when the body is
  // complete with a pipelined request after it (buffered or read later). `consumed` is what
  // `in` held of this request when the handler ran; without a reader, bytes beyond it are
  // already a pipelined request and end the watch without a loss. `reading` is true while
  // a read is outstanding: `detach()` is refused then. `start_on_read` lets the body
  // reader restart the watch as it returns to the handler; false during the post-handler
  // drain.
  //
  // The read may outlive its request, and is then the next one's (respond_awaited decides it,
  // and is the only place that does). `task` stays valid, and `dropped` and `reader`, which the
  // handler's end takes away, are null. Nobody moves what `in` holds meanwhile: who takes the
  // read's result (take_read) drops the `consumed` bytes.
  struct peer_watch {
    vtr::lease* in = nullptr;
    io::cancel_source* dropped = nullptr; // handler stop, requested on loss
    io::cancel_source quit;               // cancels the watch's read
    vtr::task<void> task;                 // watch_peer, until its end is taken
    body_reader* reader = nullptr;
    std::size_t consumed = 0; // bytes of `in` holding this request
    peer_loss lost = peer_loss::none;
    bool reading = false;
    bool start_on_read = false;
  };
  // What a buffered handler's response sends (next() in turn): the head's own buffers when it
  // did not fit in front of the body, `first`, the body's further buffers, then `second` when
  // not empty; none when the response is held (decision 0052). `more` holds the buffers (the
  // response's); `refund` holds a forwarded body's budget charge until the sends are done.
  struct reply {
    failure error{};
    vtr::lease first, second;
    retained refund;
    response_more more;
    bool keep = false, detached = false;
    // Nothing of the handler's to send, and the connection ends, after a 503 when it was for
    // want of memory (`refused`). `taken` is whether the handler took the buffer.
    static reply none(bool taken, bool refused) noexcept {
      reply r;
      r.detached = taken;
      if (refused)
        r.error = {503, "no memory for the response"};
      return r;
    }
    // The next piece to send, now the caller's; empty when all went.
    vtr::lease next() noexcept {
      if (!more.holds()) [[likely]]
        return !first.empty() ? std::move(first) : std::move(second);
      return detail::next_piece(first, second, more);
    }
    // Whether the next piece is the last (computed before next(), so the send loop holds
    // no piece of its own across the await).
    [[nodiscard]] bool last() const noexcept {
      if (!more.holds()) [[likely]]
        return first.empty() || second.empty();
      return detail::last_piece(first, second, more);
    }
    // Whether nothing is left to send.
    [[nodiscard]] bool sent() const noexcept {
      return first.empty() && second.empty() && (!more.holds() || detail::more_sent(more));
    }
  };
  // The chunked body's decoding state, across reads.
  struct chunk_state {
    chunked_decoder dec;
    std::size_t raw = 0;     // next undecoded byte of `in`
    std::size_t trailer = 0; // trailer bytes kept after the decoded body
    // The decoded body moved into the request's arena when `in` filled (spill_chunks):
    // `spilled` bytes at `body`, which has room for `room`; the rest follows in `in`.
    std::byte* body = nullptr;
    std::size_t spilled = 0, room = 0;
  };
  enum class chunk_step : std::uint8_t { more, done, failed };
  // Reads more of a body into run()'s `in`, behind what a handler has of it (room_): the lease
  // itself stays. Throws: what a refused frame throws, for room_'s block.
  auto read_more(vtr::lease& in, read_phase& ph, io::cancel_token stop) -> vtr::task<read_result>
    requires(lends_room);
  // Reads more into `in` (appending, up to its capacity) while no handler has it: the lease, with
  // the bytes `in` already holds, goes to the stream, so a stream wrapper sees a request begun
  // before the read returns. A read that the last request left under way (peer_watch) is this one:
  // none begins beside it, and it ends as one of `ph` and `stop` does.
  auto read_in(vtr::lease& in, read_phase& ph, io::cancel_token stop) -> vtr::task<read_result>;
  // When the wait for a request that ends at `idle` is over for the buffer (resting_handler).
  time::instant quiet_at(time::instant idle) const noexcept
    requires(rests)
  {
    const time::duration quiet = h_->quiet_after();
    return quiet > time::duration{} ? std::min(idle, t_->now() + quiet) : idle;
  }
  // A buffer in place of the small room, with what came there; false when the pool has none.
  bool wake(vtr::lease& in) noexcept
    requires(rests);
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
  // A Content-Length body longer than `in` holds behind the head (decision 0124 item 1):
  // gathered into `length` bytes of the request's arena (b.gathered), what `in` holds of it
  // moved there and dropped from `in` with the head (gather_from). The failure to answer: 503
  // when the arena's memory refused.
  failure start_gather(vtr::lease& in, std::size_t head_size, std::uint64_t length,
                       body_read& b) noexcept;
  // Moves what `in` holds from `from` of a gathered body into it (b.body_size bytes so far),
  // keeping only the bytes after the body in `in`; whether the body is whole.
  static bool gather_from(vtr::lease& in, std::size_t from, std::size_t length,
                          body_read& b) noexcept;
  // A chunked body that filled `in`: its decoded bytes so far move into the request's arena
  // (ck.body, grown by doubling), freeing `in` for the rest. The failure to answer: 413 when
  // nothing was decoded to move (a chunk line or the trailers alone fill `in`), 503 when the
  // arena's memory refused.
  failure spill_chunks(vtr::lease& in, std::size_t head_size, std::size_t& body_size,
                       chunk_state& ck) noexcept;
  // Room for `need` decoded bytes at ck.body; false when the arena's memory refused.
  bool spill_room(chunk_state& ck, std::size_t need) noexcept;
  // The body a buffered handler sees: in `in` behind the head, or gathered.
  static std::span<const std::byte> body_of(const vtr::lease& in, std::size_t head_size,
                                            const body_read& b) noexcept {
    return b.gathered != nullptr
               ? std::span<const std::byte>(b.gathered, b.body_size)
               : std::span<const std::byte>(in.bytes().subspan(head_size, b.body_size));
  }
  // After a request's answer `r`: drops the request's `consumed` bytes from `in` and moves the
  // pipelined ones behind them to the front. Leaves `in` alone when the connection ends, which
  // reads no more requests, and when the handler took the buffer: then `in` is another, with
  // the pipelined bytes only. Also while a read is kept, whose taker does it.
  void drop_request(vtr::lease& in, const reply& r, std::size_t consumed) const noexcept;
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
  // Reads into `in`'s spare room for a peer watch, requesting `w.dropped` (the handler's
  // stop) when the peer ends its stream or a read fails, the peer gone. Data is appended to
  // `in`; a pipelined request after a complete body (already buffered or read now) ends the
  // watch without a loss, while an incomplete body keeps it watching. `w.quit` ends it.
  // Started by resuming its handle, joined with `finished`.
  vtr::task<void> watch_peer(peer_watch& w);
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
  // Runs a handler to its first suspension or its end, before it is awaited (by `finished`):
  // the task that it returned, or one that awaits `answer`, which must outlive it. Empty, with
  // nothing run, when there is no memory for that one.
  template <class Answer>
  vtr::task<void> started(Answer& answer) noexcept {
    vtr::task<void> call;
    if constexpr (std::is_same_v<Answer, vtr::task<void>>) {
      call = std::move(answer);
    } else {
      try {
        auto&& f = coroutine_frame_allocator();
        call = detail::wait_for(std::allocator_arg, f, answer);
      } catch (...) {
        return call;
      }
    }
    call.handle().resume();
    return call;
  }
  // Starts the watch when its request has room and it is not already running; throws what
  // its frame allocation throws.
  void start_peer_watch(peer_watch& w);
  // Restarts a body reader's watch after `read()` hands bytes or its end back to the
  // handler, when `start_on_read` allows and the peer is not lost.
  void resume_watch(peer_watch* w);
  // Cancels the watch's outstanding read and joins it, leaving `w.task` empty. Every way
  // the handler ends goes through here before `in` is used again (or drained), but for the one
  // that keeps the read.
  vtr::task<void> pause_watch(peer_watch& w);
  // Whether a read of the last request's watch is kept, or has ended with nobody to take it.
  [[nodiscard]] bool keeps_read() const noexcept {
    if constexpr (watches_peer)
      return watch_.peer.task.valid();
    else
      return false;
  }
  // Ends a kept read, where there is one, for a connection that closes: what it brings is no
  // request. As pause_watch, without a frame: only the connection's own end gives this wait up.
  struct read_ended {
    peer_watch& kept;
    [[nodiscard]] bool await_ready() noexcept {
      if (!kept.task.valid())
        return true;
      kept.quit.request_cancel();
      return kept.task.done();
    }
    void await_suspend(std::coroutine_handle<> closing) noexcept {
      kept.task.handle().promise().continuation = closing;
    }
    void await_resume() {
      if (const vtr::task<void> ended = std::move(kept.task); ended.valid())
        ended.handle().promise().rethrow_failure();
    }
  };
  // The same behind a failure, which counts: one of the read's own is dropped.
  struct read_ended_too : read_ended {
    void await_resume() noexcept { this->kept.task = {}; }
  };
  // The result of a kept read that has ended: what came is at the front of `in` then. Without a
  // byte it is `timeout` for a connection that rests when its time ended the read, and else
  // `failed`, whatever did: who waits for a request then closes, in silence.
  read_result take_read(vtr::lease& in) noexcept
    requires(watches_peer);
  // After the handler (either kind): the 500 that replaces what a handler that threw left,
  // the head, and what goes out (respond's second half). `is_head` and `keep_alive` are
  // the request head's, read before the handler ran: a handler may take the arena the head
  // lives in and free it.
  reply finish_reply(vtr::lease& in, vtr::lease& out, response& rs, const detail::detach_state& ds,
                     bool threw, bool is_head, bool keep_alive, const body_read& b,
                     io::cancel_token stop) noexcept;
  vtr::task<bool> stream_request(vtr::lease& in, std::size_t head_size, request_head& head,
                                 io::cancel_token stop);
  // stream_request's steps for a handler with rooms (detail/server_rooms_send.hpp). A task that
  // is empty has nothing to do, or its frame was refused, which fails the answer.
  // The handler, as a task that tells the connection of its end.
  vtr::task<void> run_with_rooms(const request_head& head, body_reader& body, room_response& out);
  // Starts it, and sends what it writes until it ends.
  vtr::task<void> serve_rooms(const request_head& head, body_reader& body,
                              room_response& out) noexcept;
  // Whether nothing more can come of its answer: the connection closes, and ending_ knows how.
  bool torn(const room_response& out, bool threw) noexcept;
  // Ends the answer and sends the rest of it: before the rest of the request is read, when a part
  // was asked to go or has gone; else after it.
  vtr::task<void> rest_of(room_response& out) noexcept;
  vtr::task<void> rest_before_drain(room_response& out, const body_reader& body,
                                    bool threw) noexcept;
  vtr::task<void> rest_after_drain(room_response& out, bool threw, bool keep) noexcept;
  // The answer in its place, when its memory was refused or its head can't be sent.
  void note_refusal(const room_response& out, bool threw, failure& error) noexcept;
  // The watch of the request being served, and of a read that outlives it. A mixed handler's
  // streamed request (decision 0117 item 6) has its stop here: the server's or the peer's drop;
  // the request is watched for that drop (watch_peer, reading into `in`'s spare room) while the
  // handler streams, sharing the reads with its body reader. Set by start_watch before the
  // handler, ended by the handler's caller.
  struct no_stop {};
  struct request_watch {
    // The streamed handler's: response_stream::stop().
    [[no_unique_address]]
    std::conditional_t<mixed, std::optional<io::linked_cancel_source>, no_stop> stop{};
    peer_watch peer;
  };
  // For run(). At its end the watch is gone, and a read of it given up.
  struct no_watch_left {
    connection* of;
    std::exception_ptr failed{}; // what ends run(), while the watch's read is ended
    explicit no_watch_left(connection* c) noexcept : of(c) {}
    no_watch_left(const no_watch_left&) = delete;
    no_watch_left& operator=(const no_watch_left&) = delete;
    ~no_watch_left() { of->watch_.peer.task = {}; }
    // In a catch: keeps the exception. The watch forgets what lay in the frames that it ended.
    void fails() noexcept {
      failed = std::current_exception();
      of->watch_.peer.dropped = nullptr;
      of->watch_.peer.reader = nullptr;
    }
    // Throws it. (Here, so that the argument of the call has no place in run()'s frame.)
    [[noreturn]] void goes_on() { std::rethrow_exception(std::move(failed)); }
  };
  // The watch for a request whose handler is about to run; no read of it is under way.
  peer_watch& watch_request(vtr::lease& in, io::cancel_source& dropped, std::size_t consumed,
                            body_reader* reader) noexcept;
  // Throws what the watch's frame allocation throws (inside the handler's catch).
  void start_watch(vtr::lease& in, body_reader& body);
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
  // The same for the streaming kind of a handler that answers_failures, whose head may have gone
  // out: then `out` stays as it is (stream_request resets the stream); else it becomes
  // failure_response's answer, or the bare 500 (the header comment).
  void stream_failed(const request_head& head, const std::exception* what,
                     response_stream& out) noexcept;
  // One of the two, as the handler is.
  void stream_threw(const request_head& head, const std::exception* what,
                    response_stream& out) noexcept {
    if constexpr (answers_failures)
      stream_failed(head, what, out);
    else
      handler_failed(head, what);
  }

  // The response (detail/server_response.hpp).
  bool write_head(vtr::lease& out, const response_fields& rs, body_kind kind, std::uint64_t length,
                  bool keep) const noexcept;
  // A head longer than the response buffer's headroom: formatted into rs.more()'s scratch,
  // then into buffers of its own sent before the body (response_more::part::head). False
  // when the memory or the pool refused.
  bool write_long_head(response_fields& rs, body_kind kind, std::uint64_t length,
                       bool keep) const noexcept;
  std::size_t format_head_into(std::span<char> h, const response_fields& rs, body_kind kind,
                               std::uint64_t length, bool keep) const noexcept;
  template <class Put>
  static void put_prepared_fields(Put& put, std::string_view lines, bool no_content) noexcept;
  template <class Put>
  void format_head(Put&& put, const response_fields& rs, body_kind kind, std::uint64_t length,
                   bool keep, std::string_view date) const noexcept;
  vtr::task<bool> send(vtr::lease l, io::write_mode o = io::write);
  // send() of what is held alone, or of nothing. Out of line, so that no caller's frame or code has
  // a copy of the send. Throws what its frame allocation throws; it stays held then.
  [[gnu::noinline]] vtr::task<bool> send_held(io::write_mode o = io::write);
  vtr::task<bool> send_borrowed(std::span<const std::byte> data, io::write_mode o = io::write);
  vtr::task<bool> send_gather(vtr::lease g, io::write_mode o = io::write);
  static constexpr io::write_mode last_write(bool keep) noexcept {
    return keep ? io::write_mode(io::write) : io::write | io::end;
  }
  vtr::task<bool> send_raw(std::string_view s);
  vtr::task<void> send_error(std::uint16_t status, const char* why, vtr::lease* fallback = nullptr);
  vtr::lease error_response(std::uint16_t status, const char* why, vtr::lease* fallback) noexcept;
  vtr::task<void> finish(vtr::lease& scratch, io::cancel_token stop);
  // Pipelined responses (decision 0052): a buffered response whose next request is
  // already complete in the connection buffer is held and leaves with the next one's
  // (coalesced into the held response buffer while it has room), unless it has the pool's
  // last buffer, which that one needs. Every send passes what is held first.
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
  bool last_ = false;    // the request being served is the connection's last
  bool to_head_ = false; // the request being served is a HEAD, whose answer has no content
  // That request's head for a refusing_handler; null while there is none that could be read.
  struct no_head {};
  [[no_unique_address]]
  std::conditional_t<refusing_handler<Handler>, const request_head*, no_head> refused_{};
  io::cancel_token stop_{};          // run()'s, for the sends
  detail::connection_ending ending_; // what the sends and the stop leave for the close
  vtr::lease held_;                  // responses waiting to leave with the next one
  // The spare room of run()'s `in`, for the reads beside a handler.
  struct no_room {};
  [[no_unique_address]] std::conditional_t<lends_room, own_room*, no_room> room_{};
  // (Only where a handler is awaited.)
  [[no_unique_address]] std::conditional_t<watches_peer, request_watch, not_pulled> watch_{};
  // Where a connection rests: when it stops waiting for the next request. Set before each wait.
  struct no_rest {};
  [[no_unique_address]] std::conditional_t<rests, time::instant, no_rest> idle_{};
};

} // namespace vtr::http

#include <vtr/http/detail/server_body.hpp>       // IWYU pragma: export
#include <vtr/http/detail/server_head.hpp>       // IWYU pragma: export
#include <vtr/http/detail/server_response.hpp>   // IWYU pragma: export
#include <vtr/http/detail/server_rooms.hpp>      // IWYU pragma: export
#include <vtr/http/detail/server_rooms_send.hpp> // IWYU pragma: export
#include <vtr/http/detail/server_watch.hpp>      // IWYU pragma: export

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

// Starts a task without awaiting it (exec::task_scope, the executor). spawn must run the
// task now, to its first suspension: serve() hands each connection's task its stream by
// reference, which the task moves into its own frame before it first suspends, so a task
// whose frame was refused leaves the stream with the accept loop. A spawn that returns
// bool says false when it could not start the task (out of memory, decision 0124).
template <class Spawner>
concept spawner = requires(Spawner& s, vtr::task<void> t) { s.spawn(std::move(t)); };

// Spawns `work` through `sp`: whether it started (a spawn returning void always does). For
// accept loops (serve(), web_host's).
template <spawner Spawner>
bool spawn_started(Spawner& sp, vtr::task<void> work) {
  if constexpr (std::is_same_v<decltype(sp.spawn(std::move(work))), bool>)
    return sp.spawn(std::move(work));
  else {
    sp.spawn(std::move(work));
    return true;
  }
}

// The busy 503 (RFC 9110 15.6.4) an accept loop answers a connection it cannot serve
// with, in `reply`, which is empty of bytes; an empty lease when it doesn't fit there.
inline vtr::lease busy_reply(vtr::lease reply) noexcept {
  static constexpr std::string_view busy = "HTTP/1.1 503 Service Unavailable\r\n"
                                           "Content-Length: 0\r\n"
                                           "Retry-After: 1\r\n"
                                           "Connection: close\r\n\r\n";
  if (reply.capacity() < busy.size())
    return {};
  std::memcpy(reply.append(static_cast<std::uint32_t>(busy.size())).data(), busy.data(),
              busy.size());
  return reply;
}
// The same in a buffer from `pool`; empty when the pool has none it fits in.
inline vtr::lease busy_reply(buffer_pool& pool) noexcept { return busy_reply(pool.try_acquire(0)); }
namespace detail {
// Puts the head of a busy 503 in front of its body in `reply`, whose type `type` is; empties
// it when there is no room (src/response.cpp).
void busy_head(vtr::lease& reply, std::uint16_t status, std::string_view type) noexcept;
} // namespace detail
// The same with the body that `handler` writes for its refusals when it is a refusing_handler.
template <class Handler>
vtr::lease busy_reply(buffer_pool& pool, Handler& handler) noexcept {
  if constexpr (refusing_handler<Handler>) {
    vtr::lease reply = pool.try_acquire(response::header_room);
    if (reply.empty())
      return reply;
    response rs(reply);
    rs.status = 503;
    handler.refusal_response(nullptr, "no room for another connection", rs);
    detail::busy_head(reply, detail::refuses(rs.status) ? rs.status : 503, rs.content_type);
    return reply;
  } else {
    return busy_reply(pool);
  }
}

} // namespace vtr::http

#include <vtr/http/detail/server_accept.hpp> // IWYU pragma: export

namespace vtr::http {

// Accept loop; each accepted connection runs as a task `sp` spawns. At most
// `max_connections` are served at once; a further connection gets a 503 (with
// Retry-After: 1) and is closed. So does a connection whose task's frame `frames` refuses
// (out of memory, decision 0124; server_stats::frame_refusals); one that a later frame
// refusal ends is closed and counted the same, and the server goes on serving.
// `stats` must outlive every connection task (it counts them).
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
  using policy = detail::serve_policy<typename Listener::stream_type, Timers, Handler, Spawner,
                                      Frames, alloc::arena_memory*>;
  return io::accept_loop(listener, timers,
                         policy{timers, sp, conn_pool, resp_pool, handler, cfg, stats,
                                max_connections, frames, &memory},
                         stop);
}
template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner,
          vtr::frame_allocator_source Frames>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      Frames& frames) {
  using policy = detail::serve_policy<typename Listener::stream_type, Timers, Handler, Spawner,
                                      Frames, detail::own_memory>;
  return io::accept_loop(
      l, t, policy{t, sp, conn_pool, resp_pool, h, cfg, stats, max_connections, frames, {}}, stop);
}
template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop) {
  return serve(l, t, sp, conn_pool, resp_pool, h, cfg, stats, max_connections, stop,
               vtr::default_frames);
}

} // namespace vtr::http
