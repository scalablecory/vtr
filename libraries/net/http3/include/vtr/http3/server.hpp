// HTTP/3 served on a QUIC endpoint (RFC 9114; decision 0125 item 8): quic's datagram
// driver (vtr/quic/adapter.hpp) over any io::datagram_socket and io::timer_service, a
// server_connection per QUIC connection, and http's handler kinds on its requests, so the
// same handler object serves HTTP/1.1, HTTP/2 and HTTP/3 (decision 0108 item 13).
//
// The handler is one of http's kinds, chosen at compile time (only that path is built):
//   - buffered: `void operator()(const http::request&, http::response&)`, called when a
//     request's stream has ended (server_connection offers it then) and answered at once;
//   - buffered and awaited (decision 0102; 0108 item 16): the call returns an awaitable, which a
//     task of the request's own awaits (a child of the endpoint's serve: the driver goes on
//     meanwhile), one for each open request stream: as many at once as the client asks, or
//     quic::config::max_streams_bidi where that is set. One whose client reset the stream counts
//     until it ends: with that limit the client may open no other for it, without one it is taken
//     off the hundred that a client may open ahead. Its frame comes from the server's frame source,
//     `Frames` (the default pool unless named). The request's stop (http::request::stop()) is
//     requested at the server's stop, the connection's end, and the peer's reset of the stream
//     (whose response is then dropped). A pulling one (http::pulling_handler) is given the body
//     through request::streamed_body();
//   - streaming: `vtr::task<void> stream(const http::request_head&, body_reader&,
//     response_stream&)`, its task started as an awaited one's. Its response's head goes
//     with its first write or flush, each write a DATA frame; a write waits while more
//     than `write_window` octets of the stream are still queued for QUIC (the stream's
//     flow control and the peer's reading are the back-pressure), at most
//     `write_timeout`, after which the stream is reset. A flush waits, in the same bound, until
//     the socket has the packets with all that was written.
// A handler that is awaited and also streams (http::mixed_handler, decision 0117 item 1) is
// asked `streams(head)` for each request: a request it claims is served as the streaming
// kind's, the others as the awaited (or pulling) kind's.
//
// Bodies: a buffered or awaited handler's request is offered at its stream's end, its body
// gathered (up to config::max_body, past it 413). The pulled kinds (pulling, streaming,
// mixed: every server_connection's config::offer_heads) are started at the request's head
// and read the body as it arrives (body_reader, request::streamed_body): each read takes
// what QUIC holds into a piece of the request's arena, so the stream's credit grows only
// as the handler reads, and a handler that stops reading holds its peer back. A mixed
// handler that does not pull bodies has a request it does not stream gathered first, as
// an awaited one's. A pulled body's read fails, and the server answers it if the handler
// has not begun a response (a streaming response begun is reset): past config::max_body
// (invalid_argument, 413, oversized_bodies), nothing arriving for read_timeout (timed_out,
// 408, read_timeouts), no memory for the piece (no_buffer_space, 503), the stream reset or
// failed (connection_reset), the server's stop or the connection's end (canceled). What the
// handler says after canceled stands: a byte, a trailer, a status, or finish(). One that returns
// without a word has its response given up, whatever it wrote before, which is a part: 503, or a
// reset when its head has gone.
//
// The response's head: :status, a prepared set's fields (an HTTP/1.1 set's lines), then
// content-type, server, date, the handler's always_fields (http::fielded_handler; the HTTP/1.1
// and HTTP/2 hosts' Alt-Svc is not among them over HTTP/3, decision 0108 item 17),
// content-length and the added fields, names lowercased (server_connection). A buffered or
// awaited response is sent when its handler ends: its head, then its body as DATA frames,
// one per response buffer (http::response_more's included) or the forwarded body.
//
// Told: a handler with `stream_started(const quic::connection&, quic::stream_id) noexcept` is
// told the connection and request stream each call (or task) serves, just before it starts.
// With serve's `watch`, a watch with `sent(const quic::connection&) noexcept` is told after
// each turn's packets went to the socket (quic::driver::serve), so it reads which streams'
// FIN went out (quic::connection::send_ended): an event log ends a request then
// (web_host's h3_handshakes.hpp). A handler or watch without them pays nothing.
//
// One for each request: a handler with a member type `for_one`, constructible from `Handler&`, or
// from it and the connection (with `peer_endpoint()`, as http::peer_handler's), has one of them
// made for each request once the server has its head (or, for a buffered or awaited kind, all of
// it). The kinds above are then those of `for_one`, and all that concerns the request goes to its
// own: `streams`, the call, `stream`, `on_failure`, `failure_response`, `refusal_response`. The
// others stay with the handler (`always_fields`, `unix_time`, `stream_started`). The object never
// moves. It goes once its handler has returned and QUIC has taken the response's last octet, or
// the stream was reset, or the connection ended. A request that is refused before (431, or 503
// without memory for its head or its record) has none. When its constructor throws, that request is
// answered 500 and counted in handler_failures, and the others go on. One that streams some
// requests and pulls no bodies has two made for a request: the first is asked `streams` at its
// head, and goes again; the second serves it, once its body is whole.
//
// Refusals: a handler with `refusal_response` (http::refusing_handler) writes the body of what the
// server refuses itself once a request has its head and its object: 408, 413 and 503. The others
// have no content, 431 among them.
//
// A handler may throw anything (decision 0096 item 19: the per-request boundary): caught
// where it is called or awaited, counted (handler_failures), the handler's
// `on_failure(head, what) noexcept` called if it has one, then its `failure_response(head,
// what, response&) noexcept`, if it has one, writes the answer into the emptied response;
// else a bare 500. A streaming handler's failure before its head is answered the same way,
// in a response buffer taken then (none: the stream is reset); after its head the stream is
// reset (H3_INTERNAL_ERROR).
//
// Memory: each connection's
// state (its server_connection) and each request's record come from `memory`'s heap, which
// also holds the QPACK tables, streams and queues (connection.hpp, "Memory"). Datagrams come
// from `datagrams`, responses' buffers from `responses`. Without memory the program ends
// (decision 0295), and so it does when a handler throws a std::bad_alloc.
//
// Bounds (server_config, each off until set): `stall_timeout` resets a response whose queued
// octets (here, or QUIC's not acknowledged) make no progress for that long
// (H3_REQUEST_CANCELLED, stall_timeouts; a handler still writing has its write refused and
// its stop requested), each octet taken or acknowledged restarting it;
// `idle_timeout` sends a connection no request uses for that long a GOAWAY, then closes it
// (H3_NO_ERROR, idle_closes) one idle_timeout later, unless its client closes first;
// both from one timer of the server's. `max_connections_per_address` closes a connection at
// its handshake's end when that many from its address have completed theirs and are live
// (H3_EXCESSIVE_LOAD, address_refusals). No bound asks for a minimum rate: a response that
// keeps moving, however slowly, goes on.
//
// Who does not finish, or is gone: a handler with `arrival_limits request_times() const noexcept`
// has each request answered 408 that is not whole in that time (server_connection::
// expire_arriving; a pulled body's reads have read_timeout), and a PING sent to each client with a
// request open, three in each idle period of its QUIC connection. So a client that vanished in the
// middle of a request, or while a handler takes long, is noticed when that period is over
// (quic::config::idle_timeout, which has to be set), and one that waits quietly stays. Without the
// function neither is linked, and a client that never finishes keeps its place while it is awake.
//
// Stop (RFC 9114 5.2): serve's stop sends each connection a GOAWAY naming the first request stream
// it did not take, so a later request is refused (H3_REQUEST_REJECTED) and every one taken goes on.
// A client that comes after the stop is refused (CONNECTION_REFUSED) and takes no slot; one whose
// handshake had begun is closed when it ends (H3_NO_ERROR). A connection is closed
// (H3_NO_ERROR, acknowledged_closes) once its client has acknowledged its GOAWAY and every answer
// it was given, each response's last octet and end (server_connection::answers_acknowledged), and a
// closing period later (three PTOs, quic::connection::closing_period, RFC 9000 10.2), so a client
// stack that drops unread data at CONNECTION_CLOSE has handed its application the rest; never past
// drain_timeout. A client that keeps its connection after its last answer does not hold the stop.
// Else it is left to its client to close, up to `drain_timeout`; past it every one still open is
// closed (H3_NO_ERROR, drain_closes), or at once when server_config::cut is requested.
//
// Once every connection is closed and its CONNECTION_CLOSE has gone to the socket, or last_words
// after drain_timeout or the cut, the driver stops and every handler still running has its stop
// requested. So no client can hold the end: serve waits for no closing period, whose length a
// client's late acknowledgments decide. RFC 9000 10.2 permits that to a program that closes its
// socket then ("such as those that are able to close the UDP socket, MAY end these states
// earlier"), and says that one that keeps it for new connections "SHOULD NOT". The price: when the
// one datagram with the CONNECTION_CLOSE is lost, nobody sends it again, and that client learns of
// the end from its own idle timeout. It has had its answers, but for a connection that
// drain_timeout or the cut closed.
//
// Rounds: what streaming handlers write with io::more (a write without a level too) shares
// datagrams. A turn sends the full ones at once. What is left, less than one, waits while the tasks
// that are ready run once, and goes with what they bring; again so for as long as each round brings
// more, 16 times at most, and at once when no task is ready. An io::write, a flush, an end, an
// acknowledgment or anything else that goes takes it along. So it waits for no timer and no client,
// but for one case: a response that QUIC has no room for yet keeps the last of what it took, less
// than a datagram, for the rest, which waits for the client's acknowledgments anyway. Timers that
// don't run the tasks (io::gives_rounds) give no rounds: all goes with each turn.
//
// Errors are values throughout but the handler's (above): a connection or stream error is
// server_connection's; what escapes nothing else here, and every function but the
// coroutines is noexcept.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/handler.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/peer.hpp>
#include <vtr/http/room.hpp>
#include <vtr/http3/connection.hpp>
#include <vtr/http3/detail/address_shares.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/time/timer_heap.hpp>

namespace vtr::http3 {

// What the server needs beyond each connection's config.
struct server_config {
  config protocol{};            // every connection's server_connection
  std::string_view server_name; // the server field on every response; empty: none
  // A streaming write waits for its stream's queue to drain at most this long; past it the
  // stream is reset (write_timeouts). A flush: at most this long for each octet to go.
  time::duration write_timeout = time::seconds(10);
  // A streaming write waits while more than this many octets of its stream are queued.
  std::size_t write_window = 32768;
  // A pulled body's read waits for input at most this long; past it the read fails
  // (read_timeouts, 408).
  time::duration read_timeout = time::seconds(30);
  // How long a response's octets, queued here or held by QUIC and not acknowledged, may wait
  // with none of them taken or acknowledged (the client's credit closed, its acknowledgments
  // stopped): past it the stream is reset (H3_REQUEST_CANCELLED) and its queue dropped,
  // counted in stall_timeouts; a streaming handler still writing is stopped. Each octet QUIC
  // takes or the client acknowledges restarts it, so a response of any length that keeps
  // moving is never cut: a bound on a stall between writes, as nginx's send_timeout, not on
  // the whole response (server_connection::expire_stalled). Zero: no such deadline.
  time::duration stall_timeout{};
  // Connections held at once from one client address (its IP address, any port), counted
  // only once its handshake has completed (which proves the address, RFC 9000 8.1): a
  // forged source never counts. One past it is closed at its handshake's end
  // (H3_EXCESSIVE_LOAD), counted in address_refusals. Zero: no limit.
  std::size_t max_connections_per_address = 0;
  // How long a connection no request uses may stay (server_connection::idle: no request
  // open, a handler's included, and everything sent acknowledged, so a response still in
  // QUIC's stream buffer is a use): past it the connection gets a GOAWAY, counted in
  // idle_closes, and unless its client closes first, is closed (H3_NO_ERROR) this long after
  // it, so a client still reading what its QUIC stack acknowledged has that long to read it.
  // What ends a connection kept alive by PINGs, which QUIC's own idle timeout (RFC 9000
  // 10.1) never does. Zero: no such bound.
  time::duration idle_timeout{};
  // How long serve's stop lets the requests begun go on (the header comment's "Stop"): past
  // it every connection still open is closed (H3_NO_ERROR), counted in drain_closes. Zero:
  // closed at once, after their GOAWAY.
  time::duration drain_timeout = time::seconds(5);
  // Ends what a stopped server still sends, at once: every connection is closed, as at
  // drain_timeout. For a program that doesn't wait that long. Requested at serve's stop or after
  // it.
  io::cancel_token cut{};
  // How long after drain_timeout or the cut serve returns at the latest, when a connection's
  // CONNECTION_CLOSE can't be sent (no buffer, a socket that takes nothing or doesn't end a send,
  // whose datagram is taken back). Else it returns when the last one has gone.
  static constexpr time::duration last_words = time::milliseconds(100);

  // Refuses a protocol config that is not valid, an empty write window, a timeout that is
  // not positive and a negative stall_timeout, idle_timeout or drain_timeout.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return protocol.valid() && write_window != 0 && write_timeout > time::duration{} &&
           read_timeout > time::duration{} && stall_timeout >= time::duration{} &&
           idle_timeout >= time::duration{} && drain_timeout >= time::duration{};
  }
};

// What the server did; written only by its own coroutines and the driver's turns.
struct server_stats {
  std::uint64_t connections = 0;         // QUIC connections whose handshake completed
  std::uint64_t requests = 0;            // requests given to the handler
  std::uint64_t responses = 0;           // responses whose head went
  std::uint64_t handler_failures = 0;    // the handler threw
  std::uint64_t peer_resets = 0;         // requests the peer reset or stopped while served
  std::uint64_t refused_connections = 0; // no memory for a connection's state: closed
  std::uint64_t refused_requests = 0;    // no memory for a request's record: 503
  std::uint64_t no_frame = 0;            // no frame for a handler's task: 503
  std::uint64_t no_response_buffer = 0;  // no response buffer: 503
  std::uint64_t oversized_heads = 0;     // more fields than a head holds: 500
  std::uint64_t invalid_status = 0;      // a status outside 200 to 599: 500
  std::uint64_t write_timeouts = 0;      // streaming writes and flushes past write_timeout: reset
  std::uint64_t read_timeouts = 0;       // pulled body reads that waited read_timeout: 408
  std::uint64_t oversized_bodies = 0;    // pulled bodies past config::max_body: 413
  std::uint64_t stall_timeouts = 0;      // responses past server_config::stall_timeout: reset
  std::uint64_t address_refusals = 0;    // past max_connections_per_address: closed
  std::uint64_t idle_closes = 0;         // no request past idle_timeout: GOAWAY, then closed
  std::uint64_t drain_closes = 0;        // open at a stop's drain_timeout: closed
  std::uint64_t acknowledged_closes = 0; // a stop's: closed once every answer was acknowledged
  std::uint64_t running_peak = 0;        // the most handler tasks at once
  // Requests the connections answered without the handler (http3::stats' answered_here:
  // 413, 431 and 503) or reset with a stream error (stream_errors): added after each turn
  // of a connection and when its state goes.
  std::uint64_t protocol_answers = 0;
};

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

// A request's handler task: started by hand, its frame from its server's `Frames` (its
// first argument's task_frames(); none: a null handle), destroyed by the server once its
// end_of_run is reached. Its header (vtr/coro/async_frame.hpp) ends a chain: nothing
// awaits it.
template <class Frames>
struct request_run {
  struct promise_type : async_frame {
    static void* operator new(std::size_t size) noexcept
      requires std::same_as<Frames, alloc::default_pool>
    {
      return alloc::default_pool::allocate(size);
    }
    // Always inlined, as vtr/coro/frame.hpp's are: the frame's size is a constant there.
    template <class Self, class... Args>
      requires(!std::same_as<Frames, alloc::default_pool>)
    VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t size, Self& self,
                                                     Args&...) noexcept {
      return frame_try_allocate(size, self.task_frames());
    }
    static void operator delete(void* frame, std::size_t size) noexcept {
      if constexpr (std::same_as<Frames, alloc::default_pool>)
        alloc::default_pool::deallocate(frame, size);
      else
        frame_deallocate(frame, size);
    }
    static request_run get_return_object_on_allocation_failure() noexcept { return {}; }
    request_run get_return_object() noexcept {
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
      vtr::panic("http3: an exception escaped a request's handler task");
    }
  };
  std::coroutine_handle<promise_type> handle;
};
} // namespace detail

// HTTP/3 on one QUIC endpoint (the header comment).
template <io::datagram_socket Socket, io::timer_service Timers, class Handler,
          class Frames = alloc::default_pool>
class server {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  // Every argument is referenced and must outlive the server. `socket` is the endpoint's
  // UDP socket (failures as values: io::legacy_datagram_socket), `datagrams` its buffers
  // (at least 1500 octets each), `responses` the response buffers, `memory` the heap and
  // the requests' arenas, `frames` the handler tasks' coroutine frames (the datagram
  // driver's and serve's come from the default pool). Panics unless `cfg.valid()`.
  server(Socket& socket, Timers& timers, buffer_pool& datagrams, buffer_pool& responses,
         Handler& handler, alloc::arena_memory& memory, const server_config& cfg,
         server_stats& stats, quic::driver_stats& driver_stats,
         Frames& frames = vtr::default_frames) noexcept;
  server(const server&) = delete;
  server& operator=(const server&) = delete;
  // Requires that serve has returned (or never ran).
  ~server();

  // Serves `ep`'s connections until `stop`, then drains them (the header comment's "Stop");
  // returns once every connection is closed and was told so, every handler has ended and every
  // connection's state is gone. Close the socket then, or serve again: what is left of a closing
  // period goes on with the next serve.
  vtr::task<void> serve(quic::endpoint& ep, io::cancel_token stop);
  // As serve, and after each turn of a connection (one the driver ran for a datagram, a
  // timer or a wake, and the last one a timer's close adds) calls `watch.turned(conn)`,
  // which must be noexcept: what a host reads a connection's state from (its handshake's
  // start, confirmation or failure) with no hook in quic. `watch` must outlive the call.
  // When the watch has `bool may_go_on(conn)`, noexcept too, that is called before each turn, for
  // a host that decides whether it has room for a client that has just proven its address. False,
  // once the host has ended the connection (quic::endpoint::refuse) and only until its handshake
  // is over: no request of that client reaches the handler, also none that came with the end of
  // the handshake.
  template <class Watch>
  vtr::task<void> serve(quic::endpoint& ep, io::cancel_token stop, Watch& watch);
  // As serve(ep, ending), for a handler with an object for each request, with a time for the last
  // answers: at `ending` the drain begins, and the stop of the streaming handlers is requested,
  // which have no end of their own. At `stop`, requested with `ending` or after it, that of the
  // others: what they answer then is sent until drain_timeout, which runs from `ending`, or
  // server_config::cut.
  vtr::task<void> serve(quic::endpoint& ep, io::cancel_token ending, io::cancel_token stop)
    requires handler_for_each<Handler>;
  // The same with a watch, as above.
  template <class Watch>
  vtr::task<void> serve(quic::endpoint& ep, io::cancel_token ending, io::cancel_token stop,
                        Watch& watch)
    requires handler_for_each<Handler>;

  // The pulled body and a streaming handler's response (detail/server_stream.hpp).
  class body_reader;
  class response_stream;
  // A buffered response: http::response, with what the server reads of it.
  class response : public http::response {
  public:
    using http::response::response;
    [[nodiscard]] const http::prepared_view& h1_prepared() const noexcept { return prepared_; }
    // A failure's start: a 500 with nothing the handler set or wrote.
    void discard() noexcept {
      reset_fields();
      (void)take_forwarded();
      clear_body();
      status = 500;
    }
  };

  // Connections whose state is held (live or ending), and handler tasks running.
  [[nodiscard]] std::size_t sessions() const noexcept { return session_count_; }
  [[nodiscard]] std::size_t running() const noexcept { return running_; }
  // The driver, for its wake(connection) (a task that queued output outside a turn calls it).
  [[nodiscard]] quic::driver<Socket, Timers>& datagram_driver() noexcept { return driver_; }
  // The handler tasks' frame source. For detail::request_run only.
  [[nodiscard]] decltype(auto) task_frames() const noexcept { return frames_.get(); }

private:
  struct session;
  struct run;
  struct turn;
  template <class Watch>
  struct watched_turn;
  struct end_of_run;
  struct all_ended;

  // What serves one request, and whether that is an object of its own.
  using one = typename detail::serves_one<Handler>::type;
  static constexpr bool one_each = handler_for_each<Handler>;
  // The handler's kinds (the header comment), as http2's server names them.
  static constexpr bool has_stream =
      requires(one& h, const http::request_head& hd, body_reader& b, response_stream& w) {
        { h.stream(hd, b, w) } -> std::same_as<vtr::task<void>>;
      };
  static_assert(!http::room_handler<one, body_reader> || has_stream,
                "this handler's stream() wants a response with rooms, which HTTP/3 doesn't give "
                "yet: write one beside it that takes `http::plain_stream auto& out` "
                "(vtr/http/room.hpp)");
  static constexpr bool mixed = has_stream && http::mixed_handler<one> &&
                                requires(one& h, const http::request& rq, response& rs) {
                                  { h(rq, rs) } -> http::awaited_result;
                                };
  static constexpr bool streaming = has_stream && !mixed;
  static constexpr bool awaited =
      !streaming && requires(one& h, const http::request& rq, response& rs) {
        { h(rq, rs) } -> http::awaited_result;
      };
  static constexpr bool pulling = awaited && http::pulling_handler<one>;
  static constexpr bool tasked = awaited || streaming;
  static constexpr bool streamed = streaming || mixed;
  // Requests offered at their heads, bodies pulled (the header comment's "Bodies").
  static constexpr bool pulled = streaming || pulling || mixed;
  // Requests have a time to arrive, and quiet clients are asked whether they are there.
  static constexpr bool timed = requires(const Handler& h) {
    { h.request_times() } noexcept -> std::same_as<arrival_limits>;
  };
  // The object of a request, as functions take it: nothing where all have the handler.
  struct same_for_all {};
  using whose = std::conditional_t<one_each, one*, same_for_all>;

  // The driver's turn for one QUIC connection (detail/server_impl.hpp).
  void on_turn(quic::connection& c) noexcept;
  session* open_session(quic::connection& c) noexcept;
  void leave(session& s) noexcept;
  void close_session(session& s) noexcept;
  void free_session(session& s) noexcept;
  void count_answers(session& s) noexcept;
  void on_reset(session& s, quic::stream_id id) noexcept;
  void stop_run(session& s, quic::stream_id id) noexcept;
  static void cut(run& r) noexcept;
  // The deadlines. A turn asks its connection for each bound that is set (stall_timeout,
  // idle_timeout, a stop's close) and puts the first in alarms_; the one timer runs for the
  // first of all, and gives a turn to those that are due and to no other.
  [[nodiscard]] time::instant watch_stalls(session& s) noexcept;
  [[nodiscard]] time::instant watch_idle(session& s) noexcept;
  [[nodiscard]] time::instant watch_clients(session& s) noexcept; // of a `timed` handler
  void set_alarm(session& s, time::instant at) noexcept;
  void arm_timer() noexcept;
  static void timer_fired(io::cancel_registration* r) noexcept;
  // The stop's drain (the header comment's "Stop"): begun by serve's stop; a turn's part of
  // it for a connection's state, and for the connection.
  void watch_stop(quic::endpoint& ep, io::cancel_token stop) noexcept;
  void end_serve() noexcept;
  static void stop_requested(io::cancel_registration* r) noexcept;
  static void cut_requested(io::cancel_registration* r) noexcept;
  void begin_drain() noexcept;
  void bound_end() noexcept;
  [[nodiscard]] static bool open(const quic::connection& c) noexcept;
  [[nodiscard]] time::instant drain(session& s) noexcept;
  void end_drained(quic::connection& c) noexcept;
  void end_if_drained() noexcept;
  // The rounds (the header comment's "Rounds"): whether the turn that ends has one before its tail
  // goes, decided at its end, and the driver's question after its datagrams.
  static constexpr bool takes_rounds = streamed && io::gives_rounds<Timers>;
  static constexpr std::uint8_t most_rounds = 16; // in which 72 octets each fill a datagram
  void end_or_round(session& s) noexcept;
  [[nodiscard]] static bool waits_for_round(quic::connection& c) noexcept;
  void wake_writer(session& s, quic::stream_id id) noexcept;
  // For flushes (detail/server_stream.hpp): the turn's packets are with the socket, but for some
  // that it refused; and what a response still has to put into one.
  void packets_sent(quic::connection& c) noexcept;
  void packets_missed(quic::connection& c) noexcept;
  [[nodiscard]] static std::uint64_t owed(run& r) noexcept;
  void wake_reader(session& s, quic::stream_id id) noexcept;
  // Requests: started (detail/server_impl.hpp), answered (detail/server_answer.hpp).
  void start(session& s, quic::stream_id id) noexcept;
  void refuse(session& s, quic::stream_id id, std::uint16_t status) noexcept;
  void refuse_unserved(session& s, quic::stream_id id, std::uint16_t status) noexcept;
  run* add_run(session& s, quic::stream_id id) noexcept;
  void drop_run(run& r) noexcept;
  std::coroutine_handle<> run_ended(run& r) noexcept;
  // The objects for each request (detail/server_one.hpp).
  [[nodiscard]] static whose object_of(run& r) noexcept;
  [[nodiscard]] one& handler_of(whose request) noexcept;
  bool make_one(session& s, run& r) noexcept;
  bool awaits_whole(session& s, const http::request_head& head) noexcept;
  void returned(run& r) noexcept;
  void drop_written(session& s, quic::stream_id id) noexcept;
  void drop_written(session& s) noexcept;
  void stop_streams(session& s) noexcept;
  void refuse_run(run& r, std::uint16_t status) noexcept;
  void call_buffered(session& s, quic::stream_id id, const http::request_head& head,
                     std::span<const std::byte> body, alloc::arena& arena, whose request) noexcept;
  void answer(session& s, quic::stream_id id, response& rs, vtr::lease& rb) noexcept;
  template <class Fields>
  [[nodiscard]] std::uint16_t send_head(session& s, quic::stream_id id, const Fields& rs,
                                        const http::prepared_view& prepared, std::uint64_t length,
                                        bool end, io::write_level level = io::flush) noexcept;
  void handler_failed(whose request, const http::request_head& head,
                      const std::exception* what) noexcept;
  void handler_failed(whose request, const http::request_head& head, const std::exception* what,
                      response& rs, vtr::lease& rb) noexcept;
  static detail::request_run<Frames>
  run_awaited(server& self, run& r, const http::request_head& head, std::span<const std::byte> body,
              alloc::arena& arena, vtr::lease rb, io::cancel_token stop);
  static detail::request_run<Frames> run_streamed(server& self, run& r,
                                                  const http::request_head& head,
                                                  std::span<const std::byte> body,
                                                  alloc::arena& arena, io::cancel_token stop);
  void stream_failed(run& r, const http::request_head& head, const std::exception* what,
                     response_stream& out) noexcept;
  // Every connection has a turn: for what concerns all of them (a stop, and its end).
  void wake_all() noexcept { driver_.wake(); }
  // Only `s`'s has: what every request does, whose cost must not grow with the connections.
  void wake(const session& s) noexcept;

  Timers* timers_;
  buffer_pool* responses_;
  Handler* h_;
  alloc::arena_memory* memory_;
  const server_config* cfg_;
  server_stats* stats_;
  quic::driver<Socket, Timers> driver_;
  // The driver's stop and every handler's: requested when the drain ends (every connection closed
  // and told so, or last_words past), serve's stop having begun it.
  io::cancel_source drive_;
  std::optional<typename Timers::deadline> end_; // while draining: requests drive_ (bound_end)
  io::cancel_token stop_;                        // drive_'s token, for the handlers
  quic::endpoint* ep_ = nullptr;                 // serve's, while it runs
  bool draining_ = false;       // serve's stop came: GOAWAY sent, new clients refused
  time::instant drain_until_{}; // then: past it, every connection still open is closed
  bool drain_over_ = false;     // it is past, and every connection was given a turn for it
  struct stop_alarm : io::cancel_registration { // on serve's stop: begin_drain
    server* self = nullptr;
  };
  stop_alarm stop_reg_;
  stop_alarm cut_reg_; // on server_config::cut, while draining: the drain ends
  using session_list = intrusive_list<session>;
  session_list sessions_; // every connection's state, live or ending
  std::size_t session_count_ = 0;
  time::timer_heap alarms_;       // the live ones that have a deadline
  detail::address_shares shares_; // with max_connections_per_address: the live ones' addresses
  std::size_t running_ = 0;       // handler tasks not yet ended
  std::coroutine_handle<> serve_waiter_{}; // serve, waiting for the last task to end
  [[no_unique_address]] alloc::held_allocator<Frames> frames_; // the handler tasks' frames
  // The server's one timer (arm_timer), for alarms_ and the drain's end: `timer_` cancels
  // `timer_source_` at `timer_at_`, whose registration calls timer_fired. Armed only with
  // stall_timeout or idle_timeout set, for a `timed` handler or while draining; in this order so
  // the timer goes before the registration and its source.
  struct alarm : io::cancel_registration {
    server* self = nullptr;
  };
  io::cancel_source timer_source_;
  alarm alarm_reg_;
  std::optional<typename Timers::deadline> timer_;
  time::instant timer_at_{};
};

} // namespace vtr::http3

#include <vtr/http3/detail/server_answer.hpp> // IWYU pragma: export
#include <vtr/http3/detail/server_impl.hpp>   // IWYU pragma: export
#include <vtr/http3/detail/server_one.hpp>    // IWYU pragma: export
#include <vtr/http3/detail/server_stream.hpp> // IWYU pragma: export
