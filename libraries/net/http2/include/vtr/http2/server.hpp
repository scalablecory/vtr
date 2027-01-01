// HTTP/2 server over any io::byte_stream and io::timer_service (decision 0048): cleartext
// with prior knowledge (RFC 9113 3.3), the client sending the preface first, or over TLS
// once ALPN chose `h2` (the caller's: web_host::https_server dispatches on it).
//
// The handler is one of http's kinds (the same object can serve both protocols), chosen at
// compile time:
//   - buffered: `void operator()(const http::request&, http::response&)`, called when a
//     request's END_STREAM arrives;
//   - buffered and awaited (decision 0102; 0108 item 16): the call returns an awaitable
//     (http::awaited_result), which a task of the stream's own awaits, a child of the
//     connection's coroutine: the connection goes on reading, writing and starting other
//     streams' handlers meanwhile, at most one per open stream, so at most
//     SETTINGS_MAX_CONCURRENT_STREAMS (`protocol.max_concurrent_streams`) at once. The
//     task's frame comes from the default pool (alloc::default_pool), not the request's
//     arena: a handler may give that arena back (take_arena, then release) while the task
//     still runs (see Memory below). No frame: 503 (no_frame). The handler's request
//     carries a stop (http::request::stop()) requested when the server stops, the
//     connection ends, or the peer resets the stream (RST_STREAM); a reset stream's
//     response is dropped when the handler ends, and its slot is held until then: a new
//     stream that finds every slot held waits for one, unread, for room_wait at most, and is
//     then refused (REFUSED_STREAM). A pulling one
//     (http::pulling_handler) is called at the request's HEADERS instead and pulls the
//     body through request::streamed_body();
//   - streaming: `vtr::task<void> stream(const http::request_head&, body_reader&,
//     response_stream&)`, its task started at the request's HEADERS, as an awaited one's.
//     The body comes as its DATA arrives (detail/server_stream.hpp has the readers'
//     contracts). What it writes with io::more, the default level, needs no further act of it: the
//     connection takes it in its next turn, when the handler waits for something. So its head goes
//     with the first bytes, and has a length only if the handler gave one, or returned before it
//     waited.
// A handler that is awaited and also streams (http::mixed_handler, decision 0117 item 1) is asked
// `streams(head)` at each request's HEADERS: a request it claims is served as the streaming kind's,
// the others as the awaited (or pulling) kind's. A streamed request's response_stream::stop() is
// requested at the stream's RST_STREAM, the connection's end and the server's stop. A pulled body
// (the pulling and streaming kinds) is held in at most body_buffers conn_pool buffers per stream
// (one more while the reader holds the front of the first), so a connection's at most its
// concurrent streams times that: the stream window advertised is at most that many input buffers'
// worth, the connection window is given back as DATA arrives and the stream's only as the handler
// reads, so a slow reader holds its own sender back and no other stream. DATA that does not fit the
// stream's body_buffers (a peer over our window before acknowledging our SETTINGS) is parked in the
// input buffer, nothing more read, until it fits, or read_timeout passes and its stream is reset
// (CANCEL; parked, parked_resets). The others are called with the head rebuilt as an
// http::request_head (pseudo fields as method, target and host, version_major 2) and the whole
// body. The response goes out as HEADERS (:status, the prepared set: an HPACK image or an HTTP/1.1
// set's fields, then content-type, server, date, the handler's always_fields, content-length, the
// added fields) and DATA under flow control; the responses of every open stream are interleaved by
// RFC 9218 priority. The handler gets an http2::response, an http::response that also takes a
// prepared HPACK set (http2::prepare). An http::prepared_head it uses that its handler lists (the
// member type prepared_heads, an http::head_list) goes as that head's HPACK image
// (http2::prepared_head), :status included; one it does not list is encoded field by field. A
// handler that names alternative services (alt_svc_handler) has them sent once per connection in an
// ALTSVC frame on stream 0 (RFC 7838 4), before a response's HEADERS. Told: a handler with
// `response_written(std::uint32_t stream) noexcept` is told a stream's id once its slot has ended
// and the flush that carried its last frame (the response's END_STREAM, or a reset) has handed it
// to the stream, which may hold it a little longer (io::more); one whose task still runs then, at
// the task's end (after the next flush if out_ holds bytes then). With
// `stream_started(std::uint32_t stream) noexcept` it is told the id of the stream each call (or
// task) serves, just before it starts. An event log ends a request when its response is written
// (web_host's delivery.hpp); a handler without them pays nothing. The streams held for one flush
// are a table from the connection's memory, as many as end before it; only a stream that finds the
// table full and the memory refusing to grow it is told a flush early.
//
// One for each request: a handler with a member type `for_one`, constructible from `Handler&`, has
// one of them made for each request, in the stream's slot, once the request's head is stored. The
// kinds above are then those of `for_one`, and all that concerns the request goes to its own:
// `streams`, the call, `stream`, `on_failure`, `failure_response`. What concerns the connection
// (`always_fields`, `prepared_heads`, `alt_svc`) and what is told with a stream's id stays with
// the handler. The object never moves. It goes when its slot is free: after its handler has
// returned and its response's last octets are in the connection's output (or its stream was reset),
// so before `response_written` is told. At the connection's end run() waits for every handler
// first, so nothing of a request is still to be woken when its object goes. A request that is
// refused before that (431, or 503 without memory for its head) has none. When its constructor
// throws, that request is answered 500 and counted in handler_failures, and the others go on.
//
// A handler may throw anything (decision 0096 item 19: the per-stream boundary). The
// throw is caught where the handler is called or awaited, counted (handler_failures), and
// the handler's `on_failure(const http::request_head&, const std::exception*) noexcept` is
// called if it has one; then its `failure_response(head, what, response&) noexcept`, if it
// has one, writes the answer into the emptied response, else the answer is a bare 500.
// A buffered or awaited response is held until the handler has ended, so its failure
// always comes before the stream's HEADERS. A streaming handler's failure before its head
// is answered the same way, failure_response writing into a response buffer (taken after
// what the handler had written and not handed on went back) sent in place of the
// stream's, with a content-length; with no buffer, a forwarded body or an abort()ed
// response it is the bare 500. Its failure after its head resets the stream
// (INTERNAL_ERROR), as http's "after the head" row.
//
// One coroutine per connection reads frames, calls handlers and writes; it reads only when nothing
// can be written (decision 0048), each write under a deadline, and each read too unless an awaited
// handler is running (its own deadlines bound it, as http's). Memory: the connection storage
// (`Storage`, in the connection object); from `conn_pool`, which it may share with HTTP/1.1's
// connections, an input buffer for the connection's life, an output buffer while it has something
// to write (given back before each read that finds nothing to send, taken again after it), and one
// per buffered request with a body (the body, up to limits.max_body: one longer than the buffer
// moves into the slot's arena, below, and grows there); one from `resp_pool` per response until it
// is sent, and further ones for a body past it (http::response_more, the response's own memory,
// with the fields past inline_fields and a streamed response's trailers); and an arena per stream
// slot (alloc::arena) over the composition's alloc::arena_memory (as http::connection's; decision
// 0114): the head (method, path, authority and fields, copied out of the decoded list when the
// HEADERS arrive), a gathered body and the trailers live there, with what the handler allocates,
// until the stream ends unless the handler takes it. The connection reads what it needs of the head
// (whether it is a HEAD request) when the HEADERS arrive, and nothing of it after a take, which may
// be into a local the handler's return or unwinding releases: on_failure and failure_response then
// get an empty head, and a pulling handler that takes before its body's end gets no trailers. A
// refusal of that memory is answered 503 (arena_refusals). A conn_pool buffer needs
// connection::min_full_input octets for input and response_room + 64 for output, not a whole frame:
// a frame longer than the input buffer is taken in pieces (connection.hpp, "Input"), and frames are
// written to fit the output buffer. A pool that runs dry is out of memory, answered at once
// (decision 0124): with no buffer for its input or output the connection closes (no_buffer); a
// request with no buffer for its body is refused (refused_no_buffer, REFUSED_STREAM: retryable),
// and a pulled body that finds none fails (503 before the response's head, else RST_STREAM).
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <coroutine>
#include <cstdint>
#include <cstring>
#include <exception>
#include <new>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/room.hpp>
#include <vtr/http/server.hpp>
#include <vtr/http2/connection.hpp>
#include <vtr/http2/prepared.hpp>
#include <vtr/http2/rounds.hpp>
#include <vtr/io/accept_gate.hpp>
#include <vtr/io/accept_loop.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http2 {

// What a response held back by flow control waits for (decision 0244 amendment A4), told to
// a handler with `window_waiting(std::uint32_t stream, const window_wait&) noexcept` once
// each time the response starts to wait (arm_windows: only with server_config's
// window_timeout set, whose deadline it carries), and `window_waited(std::uint32_t stream)
// noexcept` once when a DATA frame of it goes again (fill_output). A stream reset or ended
// while it waits is told no `window_waited`: its end is the wait's end.
struct window_wait {
  bool connection = false; // the connection's window is closed (else the stream's)
  std::int64_t window = 0; // the closed window's credit, in bytes (0, or below after SETTINGS)
  std::size_t pending = 0; // the response's bytes waiting to be sent
  time::instant until{};   // when the stream is reset if no DATA of it goes (window_timeout)
};

struct server_config {
  config protocol{}; // its side is taken as server
  // max_body. A request's fields are bounded by the protocol's max_header_list_size and
  // the decoder's field table, not by max_head.
  http::limits limits{};
  time::duration idle_timeout = time::seconds(30); // no stream open and nothing received
  time::duration read_timeout = time::seconds(30); // streams open and nothing received
  // One write. From the server's stop on also all that is left of a streamed response, and a
  // response's wait for window when window_timeout is zero.
  time::duration write_timeout = time::seconds(30);
  time::duration linger = time::seconds(1); // draining input before close
  std::string_view server_name = "vtr";
  time::duration accept_backoff = time::milliseconds(100);
  // Buffered request bodies being received at once on one connection, each holding a
  // conn_pool buffer; more are refused (REFUSED_STREAM, retryable). A pulled body is not
  // counted: it holds at most body_buffers + 1 buffers, a connection's pulled bodies at
  // most its concurrent streams' worth of that (server.hpp's header comment). The pool is
  // shared first come, first served: what one connection holds the others' next take
  // finds missing, and that take is refused at once.
  std::uint32_t max_request_buffers = 4;
  // A request's whole receipt, from its HEADERS to its END_STREAM, whatever arrives in
  // between (HTTP/1.1's head_timeout and body_timeout together): past it a request whose
  // body is buffered is answered 408 and its stream ended (RST_STREAM NO_ERROR, RFC 9113
  // 8.1), and a pulled body fails its reader with timed_out (408 when the response has not
  // started), counted in request_timeouts; the connection's other streams go on. Zero: no
  // such deadline (a peer that sends a frame before each read_timeout keeps its request
  // open). The handler's own time, after END_STREAM, is not counted.
  time::duration request_timeout{};
  // How long a response may wait for flow-control window (RFC 9113 5.2, 6.9: the peer's
  // stream or connection window closed) with no DATA of it sent: past it the stream is reset
  // (RST_STREAM CANCEL) and its buffers go back, counted in window_timeouts; a streaming
  // handler still writing is stopped, its writes refused; the connection's other streams go
  // on. Each DATA frame of the stream sent restarts it: a bound on a stall, not on the whole
  // response (HTTP/1.1's write_timeout on one send). Zero: no such deadline before the stop (a
  // client that never reopens a window, and sends a frame before each read_timeout, holds it).
  time::duration window_timeout{};
  // How long the client may take over what comes in one go: its preface with its SETTINGS (from
  // the connection's start), a request's field block from the first octet of its HEADERS to the
  // end of the last CONTINUATION, and each other frame but DATA (HTTP/1.1's head_timeout). Only
  // the time in which the connection waits for the client's octets counts, not that of its
  // writes. When it is used up the connection reads on for as long as each read finds octets at
  // once, and then ends with GOAWAY, whatever else it carries, for nothing after a frame that is
  // not whole can be read; counted in timeouts. Zero: no such deadline (a client that sends an
  // octet before each idle_timeout keeps its connection for ever).
  time::duration head_timeout{};

  // Refuses a protocol config that is not valid, a timeout or accept backoff that is not
  // positive (a backoff of 0 would spin on a failing accept), a negative linger,
  // request_timeout, window_timeout or head_timeout, and no
  // request buffers (every request with a body would be refused). serve() returns at once
  // and a server_connection closes its stream at once (counted in invalid_config) when the
  // config is not valid. A server_connection whose handler's always_fields are not a
  // response field set (http::handler_fields_ok) closes the same way.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const time::duration zero{};
    return protocol.valid() && idle_timeout > zero && read_timeout > zero && write_timeout > zero &&
           linger >= zero && accept_backoff > zero && max_request_buffers > 0 &&
           request_timeout >= zero && window_timeout >= zero && head_timeout >= zero;
  }
};

struct server_stats {
  std::uint64_t connections = 0, requests = 0, responses = 0,
                no_buffer = 0, // connections closed for want of their input or output buffer
      refused_no_buffer = 0,   // streams refused or failed: max_request_buffers, or no body buffer
      buffers_peak = 0,        // the most conn_pool buffers one connection held at once
      too_large = 0,           // answered 431: fields over the limits
      arena_refusals = 0,      // answered 503: the request arena's memory refused
      body_too_large = 0,      // answered 413
      no_response_buffer = 0,  // answered 503 without a body; a streamed one reset after its head
      oversized_heads = 0,     // fields too large or HTTP/2 cannot carry: 500 (trailers: reset)
      invalid_status = 0,      // handler statuses outside 200-599: answered 500
      timeouts = 0, accept_errors = 0, rejected_connections = 0;
  std::uint64_t invalid_config = 0; // streams closed at once: server_config::valid() is false
  // Handlers that threw: answered by their failure_response, or a bare 500.
  std::uint64_t handler_failures = 0;
  // Awaited handlers not started for want of their task's frame: answered 503. And streaming
  // ones whose response's end had none: the same, or a reset after the head.
  std::uint64_t no_frame = 0;
  // Connections whose task's frame (serve()), or a frame the task needed, was refused (out of
  // memory, decision 0124): closed, counted, their handlers stopped and awaited first.
  std::uint64_t frame_refusals = 0;
  // Streams refused (REFUSED_STREAM) because as many as the connection may have open
  // (connection::stream_limit) were held, some of them reset while their awaited handlers were
  // still running.
  std::uint64_t refused_no_slot = 0;
  // Streams refused (REFUSED_STREAM, not processed: the client may retry them) because they
  // opened after the server's stop (or `ending`), between its two GOAWAY frames.
  std::uint64_t refused_stopping = 0;
  // Pulled bodies (streaming and pulling handlers): DATA that did not fit its stream's
  // body_buffers (a peer over the window before it acknowledged our SETTINGS) parked, and
  // the streams reset (CANCEL) when it still did not fit after read_timeout.
  std::uint64_t parked = 0, parked_resets = 0;
  std::uint64_t request_timeouts = 0; // requests that arrived past server_config::request_timeout
  std::uint64_t window_timeouts = 0;  // streams reset for a wait past server_config::window_timeout
  std::uint64_t stop_timeouts = 0;    // streamed responses reset a write_timeout after the stop
  std::uint64_t active = 0;
  http2::stats protocol; // every connection's core counts here
  // serve()'s failure path: each connection's end wakes an accept out of descriptors.
  io::accept_gate accept_gate;
};

// The response a handler builds: an http::response, which can also use a prepared HPACK
// set (prepared.hpp). The set's fields come before add_field's; its Server or
// Content-Type replace the connection's.
class response : public http::response {
public:
  // As http::response's: the body past `buf` and the fields past inline_fields go to
  // `more_buffers` and `memory` when given.
  explicit response(vtr::lease& buf, vtr::buffer_pool* more_buffers = nullptr,
                    alloc::arena_memory* memory = nullptr) noexcept
      : http::response(buf, more_buffers, memory) {}
  using http::response::use;
  bool use(prepared_view p) noexcept {
    if (p.use != http::prepared_for::response)
      return false;
    h2_ = p;
    if (p.status != 0)
      status = p.status;
    return true;
  }
  [[nodiscard]] const http::prepared_view& h1_prepared() const noexcept { return prepared_; }
  [[nodiscard]] const prepared_view& h2_prepared() const noexcept { return h2_; }

  // What a handler that threw left, discarded: status 500, no fields, prepared sets or
  // body (the buffer `buf` emptied, the buffers past it given back). For server_connection
  // only.
  void discard(vtr::lease& buf) noexcept {
    reset_fields();
    status = 500;
    (void)take_forwarded();
    h2_ = {};
    buf.clear(buf.headroom());
  }

private:
  prepared_view h2_{};
};

// A handler that names alternative services (RFC 7838) for the origins it answers:
// `alt_svc()` returns an Alt-Svc field value (`h3=":443"; ma=86400`), or nothing. A server
// connection sends it once, in an ALTSVC frame on stream 0 (RFC 7838 4) at the first
// request it has room for, for the origin "https://" and that request's :authority, in
// lower case and without a default port (RFC 6454 6.2). An authority with an octet that is
// not a host's, a bracketed address's or a port's, or longer than max_altsvc_authority,
// is not announced (nor is an empty value). The scheme is always https: a handler for
// cleartext HTTP/2 does not name one.
template <class Handler>
concept alt_svc_handler = requires(const Handler& h) {
  { h.alt_svc() } noexcept -> std::convertible_to<std::string_view>;
};
// The longest :authority an ALTSVC frame names: a 255-octet host name and ":65535".
inline constexpr std::size_t max_altsvc_authority = 255 + 6;

// A handler that has an object for each request ("One for each request" above).
template <class Handler>
concept handler_for_each = requires { typename Handler::for_one; };

namespace detail {
// What serves one request: the handler, or its `for_one`.
template <class Handler>
struct serves_one {
  using type = Handler;
};
template <handler_for_each Handler>
struct serves_one<Handler> {
  using type = typename Handler::for_one;
};

// The task an awaited handler runs in (server.hpp's header comment): lazy, its frame from
// alloc::default_pool, or none when the pool has no block (the call then returns an empty
// task, and the stream is answered 503). Never awaited: the connection resumes it once to
// start it, and its body ends suspended in an end_of_run awaiter (server_impl.hpp), where
// the connection destroys it. It lets nothing escape (unhandled_exception panics).
struct stream_run {
  // Its header (vtr/coro/async_frame.hpp) ends a chain: nothing awaits a stream's run.
  struct promise_type : async_frame {
    static void* operator new(std::size_t size) noexcept {
      return alloc::default_pool::allocate(size);
    }
    static void operator delete(void* frame, std::size_t size) noexcept {
      alloc::default_pool::deallocate(frame, size);
    }
    static stream_run get_return_object_on_allocation_failure() noexcept { return {}; }
    stream_run get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
#if VTR_ASYNC_FRAMES
    // The frame enters at its start and leaves at its end (async_frame.hpp).
    async_start initial_suspend() noexcept { return {*this}; }
    async_stop final_suspend() noexcept { return {*this}; }
#else
    std::suspend_always initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
#endif
    void return_void() noexcept {}
    [[noreturn]] void unhandled_exception() noexcept {
      vtr::panic("http2: an exception escaped a stream's handler task");
    }
  };
  std::coroutine_handle<promise_type> handle;
};
} // namespace detail

// One HTTP/2 connection's server (see the header comment).
template <io::byte_stream Stream, io::timer_service Timers, class Handler,
          class Storage = connection_storage<>>
class server_connection {
public:
  // A response's field block may take at most this many octets (more: 500).
  static constexpr std::size_t response_room = 4096;

  // Every argument is referenced and must outlive the connection. Each stream slot's
  // request arena draws from `memory`.
  server_connection(Stream& stream, Timers& timers, buffer_pool& conn_pool, buffer_pool& resp_pool,
                    Handler& handler, const server_config& cfg, server_stats& stats,
                    alloc::arena_memory& memory) noexcept;
  server_connection(const server_connection&) = delete;

  // Serves the connection until it has ended and every handler has returned. At `stop`: GOAWAY,
  // no new stream, and every handler's stop is requested. A streaming handler's writes are still
  // sent, until a write_timeout after the stop (or after its head, when that goes later); what is
  // left of its response then is reset (stop_timeouts). Both throw out_of_space when a frame that
  // the connection needs is refused: the stream is closed then, and every handler has returned.
  vtr::task<void> run(io::cancel_token stop) { return serve_until<false>(stop); }
  // The same with time for the last answers. At `ending`: GOAWAY, no new stream, and the stop of
  // the streaming handlers alone. The requests that are open go on, one still arriving too. At
  // `cut`, requested with `ending` or after it, the stop of the others. What they answer is
  // still sent, however slowly the client takes it, within server_config's timeouts: a caller
  // who has to end sooner ends the stream's reads and writes.
  vtr::task<void> run(io::cancel_token ending, io::cancel_token cut) {
    if constexpr (tasked)
      wake_.stop = cut;
    else
      (void)cut; // a buffered handler has returned before anybody can ask it to stop
    return serve_until<true>(ending);
  }

  // A request body a handler pulls, and a streaming handler's response
  // (detail/server_stream.hpp).
  class body_reader;
  class response_stream;

  // Connection buffers a pulled body (a streaming or pulling handler's) holds at most: the
  // stream's receive window advertised is at most this many buffers' worth.
  static constexpr std::uint32_t body_buffers = 4;
  // How long new streams wait, unread, for the slot of a handler that outlived its stream: enough
  // for one that listens to its stop. The connection reads nothing meanwhile. Each such handler is
  // waited for once, from the first stream that finds no slot.
  static constexpr time::duration room_wait = time::milliseconds(100);

private:
  friend struct server_test_access; // the count of slots in use, which nobody outside sees
  enum class read_result : std::uint8_t { data, eof, timeout, failed };
  // What serves a request: the handler, or an object of its own (the header comment's "One for
  // each request").
  using one = typename detail::serves_one<Handler>::type;
  static constexpr bool one_each = handler_for_each<Handler>;
  static_assert(!one_each || std::is_constructible_v<one, Handler&>,
                "a handler's for_one is made from the handler: for_one(Handler&)");
  // The handler asks for rooms (vtr/http/room.hpp), so its responses give them. This comes first:
  // has_stream may ask response_stream for it.
  static constexpr bool roomy = http::room_handler<one, body_reader>;
  // The handler streams (the header comment's third kind).
  static constexpr bool has_stream =
      requires(one& h, const http::request_head& hd, body_reader& b, response_stream& w) {
        { h.stream(hd, b, w) } -> std::same_as<vtr::task<void>>;
      };
  // Awaited, and streaming for the requests `streams(head)` claims (http::mixed_handler,
  // the header comment's last paragraph on kinds).
  static constexpr bool mixed = has_stream && http::mixed_handler<one> &&
                                requires(one& h, const http::request& rq, response& rs) {
                                  { h(rq, rs) } -> http::awaited_result;
                                };
  static constexpr bool streaming = has_stream && !mixed;
  // The handler's call returns an awaitable (the header comment's second kind).
  static constexpr bool awaited =
      !streaming && requires(one& h, const http::request& rq, response& rs) {
        { h(rq, rs) } -> http::awaited_result;
      };
  // An awaited handler that pulls the body (http::pulling_handler).
  static constexpr bool pulling = awaited && http::pulling_handler<one>;
  // A body pulled by its handler as it arrives, which starts at the request's HEADERS: every
  // request's, or (mixed, not pulling) a streamed request's only (pulls_body).
  static constexpr bool pulled = streaming || pulling || mixed;
  // Responses written by a streaming handler: every stream's, or a mixed handler's streamed
  // requests' (streams_out).
  static constexpr bool streamed = streaming || mixed;
  // Each stream's handler runs as a task of its own.
  static constexpr bool tasked = awaited || streaming;
  // The handler is told each stream's id before its call and when its response is written
  // whole (the header comment's "Told").
  static constexpr bool tells_streams =
      requires(Handler& h, std::uint32_t id) { h.response_written(id); };
  // The handler is told each response that starts to wait for window, and its end
  // (window_wait).
  static constexpr bool tells_windows =
      requires(Handler& h, std::uint32_t id, const window_wait& wait) {
        h.window_waiting(id, wait);
        h.window_waited(id);
      };
  // The handler answers its own failures (failure_response, decision 0105).
  static constexpr bool answers_failures =
      requires(one& h, const http::request_head& hd, const std::exception* e, response& rs) {
        h.failure_response(hd, e, rs);
      };
  // An awaited handler's task, while it runs and until the connection answers for it. The
  // pointers are into the task's frame, valid until `task` is destroyed.
  struct running {
    std::coroutine_handle<> task;      // empty: no handler running
    io::cancel_source* stop = nullptr; // the handler's stop (requested on a reset)
    response* rs = nullptr;
    vtr::lease* rb = nullptr; // the response buffer `rs` writes into
    bool ended = false;       // the task is at its end: answer, then destroy it
    bool orphaned = false;    // the stream was reset: no answer, the response dropped
    // Until when new streams may wait for this slot, whose handler outlived its stream; set once,
    // by the first that does (wait_room). Zero: none has.
    time::instant room_until{};
  };
  struct not_running {};
  struct no_rooms {};
  struct post_place; // a writer's place in its stream's line (detail/server_posts.hpp)
  // A pulled body (body_reader) and a streaming handler's response (response_stream),
  // between the stream's task and the loop (detail/server_stream.hpp). The task only posts
  // and waits; the loop moves the bytes, writes the frames, and wakes it.
  struct pulled_state {
    // Received and not yet taken by the reader: seg[0] to seg[count - 1], oldest first (the
    // reader's piece is seg[0]'s bytes; DATA is appended to the last). One more than
    // body_buffers: the first may hold bytes already taken in front of the window's.
    std::array<vtr::lease, body_buffers + 1> seg{};
    std::uint32_t count = 0;
    std::uint32_t pieces = 0;            // of the response, that the loop took (modulo 2^32)
    std::size_t handed = 0;              // bytes of seg[0] the reader holds since its read
    io::cancel_source* reader = nullptr; // the reader's wait for data, while it waits
    post_place* line = nullptr;          // the writers in post(): the first one's is `posted`
    vtr::lease posted;                   // the writer's piece, until the loop takes it
    response_stream* out = nullptr;      // the writer, whose fields the head is written from
    std::uint64_t received = 0;          // body bytes stored (limits.max_body)
    io::error error{};                   // why the body failed, once `failed`
    std::uint16_t status = 0; // what answers a failed body instead of the handler (413, 408)
    std::uint16_t answer = 0; // the task ended with its response not started: answer this
    bool failed = false;      // the body ended with an error: no more is stored
    bool posting = false;     // `posted` (perhaps empty, with `end`) waits for the loop
    bool end = false;         // the posted piece is the response's last
    // The response holds something that the loop has not taken and nobody waits for: bytes written
    // with io::more (in the writer's `pending_`, or slices), or a head whose body nobody reads. Set
    // by hold(), which tells the loop the first time; cleared as the loop or a post takes them.
    bool held = false;
    bool head_sent = false; // the response's HEADERS went out
    bool end_after = false; // END_STREAM follows `resp` (else the writer has more)
    bool refused = false;   // the loop could not take the writer's piece: the writer fails
    bool reset = false;     // the response is given up (abort, a throw after the head)
    // What the writer wrote in slices and `resp` has not taken yet (detail/server_rooms.hpp).
    [[no_unique_address]] std::conditional_t<roomy, http::detail::room_list, no_rooms> rooms{};
  };
  // A stream slot's state but its arena: emptied by assigning {} (stream_ctx::clear).
  struct slot_state {
    std::uint32_t id = 0;
    http::request_head* head = nullptr; // in the slot's arena, from the request's HEADERS
    vtr::lease req;                     // the request body, when it has one
    // A buffered body longer than `req` holds (decision 0124 item 1): `gathered` bytes at
    // `big`, in the slot's arena with room for `big_room` (grown by doubling: gather);
    // `req` stays, emptied, as the stream's body buffer for max_request_buffers.
    std::byte* big = nullptr;
    std::size_t gathered = 0, big_room = 0;
    vtr::lease resp; // response body still to send
    // The response's buffers after `resp` (taken into it as it empties: fill_output), and
    // the arena its fields past inline_fields were in.
    http::response_more more;
    http::retained fwd; // or a forwarded body
    std::size_t fwd_sent = 0;
    // When the request must have ended (server_config::request_timeout); zero: no deadline
    // (none configured, the request ended at its HEADERS, or it already passed).
    time::instant request_until{};
    // When the response must have sent more DATA (server_config::window_timeout), set by
    // arm_windows while it waits for window, cleared by each DATA frame of it sent
    // (fill_output); zero: no deadline.
    time::instant window_until{};
    bool request_done = false; // END_STREAM received
    bool answered = false;     // a response went out (an error answer, the rest dropped)
    bool sent = false;         // its response ended while its task still ran (tasked kinds)
    // The request's method is HEAD: read when its head is stored, since the head is in the
    // arena the handler may take.
    bool head_request = false;
    // The handler took the arena (http::request::take_arena, or body_reader::take_arena
    // when it took effect): the connection reads and writes nothing of the head after.
    bool taken = false;
    [[no_unique_address]] std::conditional_t<tasked, running, not_running> run{};
    [[no_unique_address]] std::conditional_t<pulled, pulled_state, not_running> body{};
    // A mixed handler's choice for this request (streams(head)), made when its head is stored.
    [[no_unique_address]] std::conditional_t<mixed, bool, not_running> streams = {};
  };
  // Whether the stream's handler writes its response through a response_stream.
  static bool streams_out(const slot_state& c) noexcept {
    if constexpr (mixed)
      return c.streams;
    else
      return streaming;
  }
  // Whether the stream's body is pulled (body_reader) rather than buffered.
  static bool pulls_body(const slot_state& c) noexcept {
    if constexpr (mixed && !pulling)
      return c.streams;
    else
      return pulled;
  }
  // A stream slot: its state, and the request's arena over the connection's memory (its
  // head, trailers, the handler's), empty but for a request in the slot that kept it.
  struct no_object {};
  struct stream_ctx : slot_state {
    alloc::arena arena;
    // The request's own object (one_each), from make_one until clear().
    [[no_unique_address]] std::conditional_t<one_each, std::optional<one>, no_object> object{};
    explicit stream_ctx(alloc::arena_memory& memory) noexcept : arena(memory) {}
    // Frees the slot: the arena's blocks go back, the state is emptied. Out of line: the
    // loops over every slot would otherwise unroll a copy per slot. The one place where the
    // request's object goes: its handler has returned. It may point into the arena, so it goes
    // first.
    [[gnu::noinline]] void clear() noexcept {
      if constexpr (one_each)
        object.reset();
      arena.release();
      static_cast<slot_state&>(*this) = {};
    }
  };
  // The connection's stream slots, each built over the same memory in a loop (an arena
  // takes its memory when built and never moves, so a std::array of them would be built
  // element by element in code). As a range it is those that a stream may be in (`used`); what is
  // behind them is empty, and a connection with one stream at a time does not read its memory.
  struct slots {
    static constexpr std::size_t count = Storage::max_streams;
    explicit slots(alloc::arena_memory& memory) noexcept {
      for (std::size_t i = 0; i < count; ++i)
        ::new (static_cast<void*>(raw + i * sizeof(stream_ctx))) stream_ctx(memory);
    }
    slots(const slots&) = delete;
    slots& operator=(const slots&) = delete;
    ~slots() { // the slots behind the range own nothing: clear() emptied them, or no stream came
      for (stream_ctx& c : *this)
        c.~stream_ctx();
    }
    // One slot more in the range, empty; null when it has all.
    stream_ctx* another() noexcept { return used == count ? nullptr : begin() + used++; }
    // The empty slots at the end leave the range.
    void trim() noexcept {
      while (used != 0 && begin()[used - 1].id == 0)
        --used;
    }
    stream_ctx* begin() noexcept { return std::launder(reinterpret_cast<stream_ctx*>(raw)); }
    stream_ctx* end() noexcept { return begin() + used; }
    const stream_ctx* begin() const noexcept {
      return std::launder(reinterpret_cast<const stream_ctx*>(raw));
    }
    const stream_ctx* end() const noexcept { return begin() + used; }

    std::size_t used = 0;
    alignas(stream_ctx) std::byte raw[count * sizeof(stream_ctx)];
  };

  stream_ctx* ctx(std::uint32_t id) noexcept;
  // A free slot, emptied, for stream `id`; null when the limit on streams is held.
  stream_ctx* new_ctx(std::uint32_t id) noexcept;
  // Makes the request's own object in its slot (one_each), the one place where one is made; false
  // when its constructor threw (counted): the slot then has none. clear() ends it.
  bool make_one(stream_ctx& c) noexcept;
  // What serves this stream's request. With one_each only after make_one.
  one& handler_of(stream_ctx& c) noexcept {
    if constexpr (one_each)
      return *c.object;
    else
      return *h_;
  }
  void release(std::uint32_t id) noexcept;

  // The awaited kind (server_impl.hpp). The handler's task: awaits the handler from its
  // one call site, and ends suspended in end_of_run, which marks the stream's context
  // ended and wakes the connection.
  static detail::stream_run run_handler(server_connection& self, stream_ctx& c,
                                        std::span<const std::byte> body, vtr::lease rb,
                                        io::cancel_token stop);
  struct end_of_run;
  // Answers for every ended handler while out_ has room for a response head (the rest wait
  // for the next turn, after a flush), and drops a reset stream's.
  void answer_ended() noexcept;
  // While `outlived` is set: whether a new stream finds every slot held, some by handlers that
  // outlived their streams, and may still wait for one. Its HEADERS stays unread then
  // (connection::hold_new_streams).
  [[gnu::noinline]] bool hold_for_room() noexcept;
  // Waits for a handler's end, or until none that outlived its stream has any of its room_wait
  // left. While they hold their slots after that, new streams are refused at once.
  vtr::task<void> wait_room();
  // Requests the stop of every handler still running. Out of line: once per connection, its
  // loop over the slots is not run()'s to carry.
  [[gnu::cold, gnu::noinline]] void stop_handlers() noexcept;
  // At each turn from the stop on: the same for the streaming handlers, whose responses have no end
  // of their own, and a reset of what is left of these responses at told_.ends.
  [[gnu::cold, gnu::noinline]] void stop_streams() noexcept;
  // A handler ended: the connection's read, when one is waiting, is canceled, so the loop
  // answers it; at the connection's end, the waiting loop is resumed instead (returned).
  std::coroutine_handle<> handler_ended() noexcept;
  struct handlers_done;

  // A handler threw (decision 0096 item 19), inside the catch: counts it, calls its
  // on_failure and failure_response when it has them, with failed_head(c), else leaves a bare
  // 500 in `rs`.
  void handler_failed(stream_ctx& c, const std::exception* what, response& rs,
                      vtr::lease& rb) noexcept;
  // The stream's head, or an empty one when the handler took the arena (c.taken): the head
  // went with it, perhaps into a local its unwinding freed. Mirrored in
  // libraries/net/http/include/vtr/http/detail/server_head.hpp's failed_head: change both.
  static const http::request_head& failed_head(const stream_ctx& c) noexcept {
    static constexpr http::request_head taken{};
    return c.taken ? taken : *c.head;
  }
  // Counted, and on_failure called.
  void handler_failed(stream_ctx& c, const std::exception* what) noexcept;
  // The same for a streaming handler that answers_failures (detail/server_stream.hpp): when its
  // head has not gone out, `out` becomes failure_response's answer (finished by run_streaming) and
  // true is returned; false leaves run_streaming's bare 500 before the head (no buffer, a forwarded
  // body, an abort()ed response), its reset after.
  bool stream_failed(stream_ctx& c, const std::exception* what, response_stream& out) noexcept;

  // False when a pulled body's DATA could not all be stored: the rest is parked.
  bool on_event(const event& ev) noexcept;
  void on_request(const event& ev) noexcept;
  void on_data(const event& ev) noexcept;
  // A buffered body's DATA that does not fit `req`: appended to the body gathered in the
  // slot's arena (c.big), what `req` held moved there first. False when the arena's memory
  // refused.
  bool gather(stream_ctx& c, std::span<const std::byte> data) noexcept;

  // The pulled kinds (detail/server_stream.hpp). A pulled body's DATA, stored for its
  // reader (the connection window reopened at once, the stream's as the reader takes it);
  // what does not fit body_buffers is parked; with no buffer from conn_pool the body fails.
  bool store_data(std::uint32_t id, std::span<const std::byte> data, bool end) noexcept;
  // The stream's body failed (`error`, answered by `status` if nonzero): no more is stored,
  // and the reader is woken to see it.
  void fail_body(stream_ctx& c, io::error error, std::uint16_t status) noexcept;
  static void wake_reader(stream_ctx& c) noexcept;
  // Starts a pulled request's handler at its HEADERS.
  void start_pulled(stream_ctx& c) noexcept;
  static detail::stream_run run_pulled(server_connection& self, stream_ctx& c, vtr::lease rb,
                                       io::cancel_token stop);
  static detail::stream_run run_streaming(server_connection& self, stream_ctx& c,
                                          io::cancel_token stop);
  // Takes what the streams named in `told_` have for the loop (detail/server_posts.hpp): their
  // heads written, their pieces queued to send.
  void take_posts() noexcept;
  void take_post(stream_ctx& c) noexcept;
  // The stream takes nothing more of its writer (it ended, or was refused): what the writer still
  // holds is dropped, and it hears so.
  void shut_writer(stream_ctx& c) noexcept;
  // take_posts looks at the stream in its next turn; tell() also wakes the loop for it.
  void mark(stream_ctx& c) noexcept;
  void tell(stream_ctx& c) noexcept;
  // The same for what they wrote in slices (detail/server_rooms.hpp): true when the stream has
  // nothing for take_post to do this turn.
  bool take_slices(stream_ctx& c) noexcept;
  // When all of `resp` is sent: gives its buffer back, which calls who waits for room, and
  // takes the next piece.
  static void next_piece(stream_ctx& c) noexcept;
  // Writes a streaming response's head for its first post: false when that post is done
  // with (refused, or the head ended the stream) or waits for room in out_.
  bool take_head(stream_ctx& c) noexcept;
  // The writer's post is done with (taken, or refused): it is woken.
  static void took(pulled_state& q, bool refused) noexcept;
  // A streaming response given up: the stream reset (INTERNAL_ERROR), what is queued dropped.
  void reset_response(stream_ctx& c) noexcept;
  // Resets stream `id` (`code`): a running handler is stopped and its body fails; else
  // the stream is released.
  void abandon(std::uint32_t id, error_code code) noexcept;
  // The DATA after `resp` ends the stream: always, but for a streaming response with more
  // to come.
  static bool ends_after(const stream_ctx& c) noexcept;
  // A pulled body's DATA that did not fit, held in in_ until it does (nothing more is read
  // meanwhile): back-pressure on the connection, up to read_timeout, then the stream is
  // reset.
  struct parked_data {
    std::uint32_t stream = 0; // 0: none
    std::span<const std::byte> data;
    bool end = false;
    time::instant since{};
  };
  // Stores the parked DATA when it fits now; waits (woken by a reader) up to read_timeout,
  // then resets its stream.
  vtr::task<void> wait_parked(io::cancel_token stop);
  bool retry_parked() noexcept;
  // Whether DATA is parked still after trying to store it again (never, for the other kinds).
  bool still_parked() noexcept;
  // Writes a response's HEADERS from `rs`'s fields (an http2::response or a
  // response_stream): content-length when `length` is given. False when it was not written:
  // answered 500 instead (fields over response_room or HTTP/2 cannot carry), or reset. The
  // added fields have no count limit: a list longer than the stack's room for the head
  // takes its table from rs->more() (no memory for it: 500 too).
  template <class R>
  bool write_head(std::uint32_t id, std::uint16_t status, stream_ctx* c, R* rs,
                  const std::uint64_t* length, bool end) noexcept;
  void on_trailers(const event& ev) noexcept;
  void buffered_trailers(stream_ctx* entry, const event& ev) noexcept;
  void complete(stream_ctx& sc) noexcept;
  void refuse(stream_ctx& sc, std::uint16_t status) noexcept;
  [[gnu::noinline, gnu::cold]] bool refuse_in_words(stream_ctx& sc, std::uint16_t status) noexcept;
  // Copies the request's head into the slot's arena (c.head); the status to answer with
  // when it cannot (503: the arena's memory refused), else 0.
  std::uint16_t store_head(stream_ctx& c, const event& ev) noexcept;
  void call_handler(std::uint32_t id, std::span<const std::byte> body, stream_ctx* c) noexcept;
  void respond(std::uint32_t id, stream_ctx& c, response& rs, vtr::lease& rb) noexcept;
  void answer(std::uint32_t id, std::uint16_t status, stream_ctx* c, bool head_request = false,
              response* rs = nullptr, vtr::lease* body = nullptr) noexcept;
  void response_done(stream_ctx& c) noexcept;
  void fill_output() noexcept;
  void look_behind(stream_ctx& c) noexcept;
  // The next DATA, or the trailers, of a response holding more than its buffer
  // (server_answer.hpp).
  [[gnu::cold, gnu::noinline]] data_written write_more(stream_ctx& c) noexcept;
  // A streamed response's last post: its trailers move to the stream (server_stream.hpp).
  [[gnu::cold, gnu::noinline]] static void keep_trailers(stream_ctx& c) noexcept;
  static bool needs_room(const event& ev) noexcept;
  // The request deadline (server_config::request_timeout) of a stream whose HEADERS did not
  // end it, from now; next_request_until_ set when no deadline is pending. Out of line, as
  // the rest of the deadline's code: a connection without one pays a compare per turn.
  [[gnu::noinline]] void start_deadline(stream_ctx& c) noexcept;
  // Whether a request's deadline has passed: next_request_until_ is set and the clock is
  // past it.
  [[gnu::cold, gnu::noinline]] bool requests_due() const noexcept;
  // Resets each stream whose window_until has passed, ends each request whose request_until has
  // (server_config has both contracts; a 408 waits for room in out_), and sets next_request_until_
  // to the earliest left.
  [[gnu::cold, gnu::noinline]] void expire_requests() noexcept;
  // Before the loop waits to read (nothing left that the windows let it send): starts the
  // window deadline of each stream whose response still has bytes to send, and puts the
  // earliest into next_request_until_. `limit`: window_timeout, or write_timeout while stopping.
  [[gnu::cold, gnu::noinline]] void arm_windows(time::duration limit) noexcept;
  // A response that waited for window past its deadline: its stream reset (CANCEL), a
  // handler still writing it stopped, its buffers given back.
  [[gnu::cold, gnu::noinline]] void window_expired(stream_ctx& c) noexcept;
  // Counts the conn_pool buffers held now into stats.buffers_peak (after each acquire).
  void note_buffers() noexcept;
  // The output buffer again after a read; false (counted in no_buffer) when the pool is dry.
  bool take_output() noexcept;
  // The connection's first step: its config looked at, its two buffers and a pulled body's
  // window. False when it cannot be served: counted, its stream closed.
  [[nodiscard]] bool may_begin() noexcept;
  // The connection's loop, run()'s. `Apart`: `stop` is run()'s `ending`, and its `cut` is in
  // wake_.stop.
  template <bool Apart>
  vtr::task<void> serve_until(io::cancel_token stop);
  // Writes out_ to the stream: with io::more when the loop comes at once with more, which the
  // stream may hold until then. What it was promised is redeemed by the next io::write, which goes
  // also when out_ is empty.
  vtr::task<bool> flush(io::write_level level);
  static constexpr bool takes_rounds = streamed && gives_rounds<Timers>; // else another_round: no
  static constexpr std::uint8_t most_rounds = 16; // in which 80 bytes each fill a packet
  static constexpr std::size_t passed_on = 4096;  // two full packets, which go with io::more
  // In place of a write that would leave a packet short: whether the loop lets every task that is
  // ready run once more, for a handler among them may bring more bytes (detail/server_posts.hpp).
  [[nodiscard]] bool another_round() noexcept;
  // Something was written that waits for no other bytes: an end, a flush, a control frame.
  void hurry() noexcept {
    if constexpr (streamed)
      told_.hurry = true;
  }
  // Whether what was received ends inside something that is to come in one go.
  [[nodiscard]] bool amid_head() const noexcept;
  vtr::task<read_result> read_more(io::cancel_token stop, bool stopping);
  vtr::task<void> finish(bool goaway);
  void clear_slots() noexcept; // at the end, when no handler runs

  Stream* s_;
  Timers* t_;
  buffer_pool* conn_pool_;
  buffer_pool* resp_pool_;
  Handler* h_;
  const server_config* cfg_;
  server_stats* stats_;
  config pcfg_;
  Storage storage_{};
  connection* c_ = nullptr;
  vtr::lease in_, out_; // out_ is empty while a read waits
  // The earliest request_until of the streams still arriving, and window_until of the
  // responses waiting for window; zero when none has one. Set by on_request and
  // arm_windows, recomputed by expire_requests.
  time::instant next_request_until_{};
  // The time for reads that is left until what the client has begun must be whole
  // (server_config::head_timeout, and all of it while nothing is begun). Taken from by read_more,
  // given back there and by the loop once it is whole.
  time::duration head_left_{};
  // `owes_`: the last write to the stream was io::more, so one with io::write must come before the
  // loop waits for anything else. `left_`: something that could go now found no room in out_, or
  // stands behind a piece that just went, so the next write is io::more; cleared by each write.
  bool owes_ = false, left_ = false;
  // What streaming handlers wrote and the loop has not sent.
  struct told_slots {
    std::uint64_t bits[(slots::count + 63) / 64]{}; // the slots that take_posts looks at next
    // For another_round, since the last write without io::more: bytes that may wait for others came
    // since the last round; something that may not wait was written; the rounds waited.
    bool gathers = false, hurry = false;
    std::uint8_t rounds = 0;
    // From the stop on: when what is left of the streamed responses is reset. Counted anew when
    // the head of one goes. Zero: no stop, or none is open.
    time::instant ends{};
  };
  struct nobody_told {};
  [[no_unique_address]] std::conditional_t<streamed, told_slots, nobody_told> told_{};
  slots ctx_;
  // The awaited kind's wake-up: the read to cancel when a handler ends, the loop to resume
  // when it waits for the last handlers, and whether one ended since the loop last looked.
  struct waking {
    io::cancel_token stop;                // run()'s (its `cut`), linked into each handler's
    io::cancel_source* reading = nullptr; // read_more's, while it reads
    std::coroutine_handle<> waiter;       // run(), while it waits for the last handlers
    unsigned running = 0;                 // handler tasks started and not yet ended
    bool woken = false;                   // a handler ended since the loop last answered
    bool over = false;                    // the loop has ended: nobody takes a post
    // A slot may be held by a handler whose stream has ended: reset, or answered in full. Set where
    // that begins, cleared by hold_for_room when it finds none.
    bool outlived = false;
  };
  [[no_unique_address]] std::conditional_t<tasked, waking, not_running> wake_{};
  [[no_unique_address]] std::conditional_t<pulled, parked_data, not_running> parked_{};
  // Whether the ALTSVC frame went out (alt_svc_handler), set once by announce.
  struct not_announcing {};
  [[no_unique_address]] std::conditional_t<alt_svc_handler<Handler>, bool, not_announcing>
      announced_{};
  // The ALTSVC frame for a request's `authority` (alt_svc_handler), unless one went out or
  // out_ lacks room for it and a response head after it.
  void announce(std::string_view authority) noexcept;
  // Wakes the loop: its read (or its wait on parked DATA) is canceled, and it looks again.
  void wake() noexcept;

  // The streams whose slot ended while out_ held unflushed bytes, told after the flush
  // (tells_streams; stream_done, told_written). `ids` is taken from the connection's memory
  // when the first is held and doubled as more are (no limit but memory); kept for the next
  // flush and given back with the connection. When the memory refuses a larger table, a
  // stream that finds no room is told at once, a flush early; those held wait for the flush.
  struct written_streams {
    alloc::arena_memory* memory = nullptr; // the connection's
    std::uint32_t* ids = nullptr;          // `room` ids, `count` of them held
    std::uint32_t count = 0, room = 0;
    written_streams() noexcept = default;
    written_streams(const written_streams&) = delete;
    written_streams& operator=(const written_streams&) = delete;
    ~written_streams() {
      if (ids != nullptr)
        memory->give(memory->ctx, ids, room * sizeof(std::uint32_t), alignof(std::uint32_t));
    }
    // Room for one more id: false when the memory refused a larger table.
    [[nodiscard]] bool make_room() noexcept;
  };
  struct not_telling {};
  [[no_unique_address]] std::conditional_t<tells_streams, written_streams, not_telling> written_{};
  // Tells the handler the stream its next call (or task) serves (tells_streams).
  void stream_started(std::uint32_t id) noexcept;
  // A stream's slot ended (release): its response, if any, is in out_ or already flushed.
  void stream_done(std::uint32_t id) noexcept;
  // After a flush: tells the handler the streams stream_done held.
  void told_written() noexcept;
};

// --- the connection loop --------------------------------------------------------------------

namespace detail {
// Serves a stream already counted in stats.active, and uncounts it at the end.
template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_counted(Stream stream, Timers& timers, buffer_pool& conn_pool,
                              buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                              server_stats& stats, io::cancel_token stop,
                              alloc::arena_memory& memory);
// serve_counted over an arena_memory of its own (pages from the default pool).
template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_counted_own(Stream stream, Timers& timers, buffer_pool& conn_pool,
                                  buffer_pool& resp_pool, Handler& handler,
                                  const server_config& cfg, server_stats& stats,
                                  io::cancel_token stop);

// serve_with's `memory` when serve() is given none: each connection has an arena_memory of
// its own (serve_counted_own). One in serve()'s frame would go when serve() returns (the
// listener closed), while the connections it spawned still run.
struct own_memory {};

// serve(), every connection's request arenas over `*memory` (alloc::arena_memory*), or over
// its own (own_memory).
template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner, class Memory, class Frames>
vtr::task<void> serve_with(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                           buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                           server_stats& stats, unsigned max_connections, io::cancel_token stop,
                           Memory memory, Frames& frames);
} // namespace detail

// Serves one accepted stream to completion, each request's arena over `memory` (which must
// outlive the connection), or over an arena_memory of its own (pages from the default
// pool) when not given.
template <class Storage = connection_storage<>, io::byte_stream Stream, io::timer_service Timers,
          class Handler>
vtr::task<void> serve_connection(Stream stream, Timers& timers, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop,
                                 alloc::arena_memory& memory);
template <class Storage = connection_storage<>, io::byte_stream Stream, io::timer_service Timers,
          class Handler>
vtr::task<void> serve_connection(Stream s, Timers& t, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop);

// Accept loop (as http::serve): at most `max_connections` at once, a further one closed at
// once (counted); one whose task's frame is refused, closed at once (frame_refusals); a
// failed accept is retried, backed off or ends the loop, never spun. Each
// request's arena draws from `memory`, which must outlive every connection, or from an
// arena_memory of its connection's own (pages from the default pool) when not given.
template <class Storage = connection_storage<>, io::stream_listener Listener,
          io::timer_service Timers, class Handler, http::spawner Spawner>
vtr::task<void> serve(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      alloc::arena_memory& memory);
template <class Storage = connection_storage<>, io::stream_listener Listener,
          io::timer_service Timers, class Handler, http::spawner Spawner>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop);
// serve() with each connection's task frame from `frames` (coro/frame.hpp; a stateful one
// outlives every connection), over an arena_memory of the connection's own.
template <class Storage = connection_storage<>, io::stream_listener Listener,
          io::timer_service Timers, class Handler, http::spawner Spawner,
          vtr::frame_allocator_source Frames>
vtr::task<void> serve(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      Frames& frames);

} // namespace vtr::http2

#include <vtr/http2/detail/server_answer.hpp>   // IWYU pragma: export
#include <vtr/http2/detail/server_dispatch.hpp> // IWYU pragma: export
#include <vtr/http2/detail/server_impl.hpp>     // IWYU pragma: export
#include <vtr/http2/detail/server_posts.hpp>    // IWYU pragma: export
#include <vtr/http2/detail/server_rooms.hpp>    // IWYU pragma: export
#include <vtr/http2/detail/server_serve.hpp>    // IWYU pragma: export
#include <vtr/http2/detail/server_stream.hpp>   // IWYU pragma: export
#include <vtr/http2/detail/server_tasks.hpp>    // IWYU pragma: export
