// HTTP/2 server over any io::byte_stream and io::timer_service (decision 0048): cleartext
// with prior knowledge (RFC 9113 3.3), the client sending the preface first, or over TLS
// once ALPN chose `h2` (the caller's: web_host::https_server dispatches on it).
//
// The handler is one of http's buffered kinds (the same object can serve both protocols),
// chosen at compile time:
//   - buffered: `void operator()(const http::request&, http::response&)`, called when a
//     request's END_STREAM arrives;
//   - buffered and awaited (decision 0102; 0108 item 16): the call returns an awaitable
//     (http::awaited_result), which a task of the stream's own awaits, a child of the
//     connection's coroutine: the connection goes on reading, writing and starting other
//     streams' handlers meanwhile, at most one per open stream, so at most
//     SETTINGS_MAX_CONCURRENT_STREAMS (`protocol.max_concurrent_streams`) at once. The
//     task's frame comes from the default pool (alloc::default_pool), not the request's
//     arena: a handler may give that arena back (take_arena, then release) while the task
//     still runs. No frame: 503 (no_frame). The handler's request carries a stop
//     (http::request::stop()) requested when the server stops, the connection ends, or the
//     peer resets the stream (RST_STREAM); a reset stream's response is dropped when the
//     handler ends, and its slot is held until then (a new stream past the slots is
//     refused, REFUSED_STREAM).
// Either is called with the head rebuilt as an http::request_head (pseudo fields as method,
// target and host, version_major 2) and the whole body. The response it builds goes out as HEADERS
// (:status, then content-type, server, date, the handler's always_fields, content-length,
// the prepared set, the added fields) and DATA under flow control; the responses of every
// open stream are interleaved by RFC 9218 priority. The handler gets an http2::response,
// an http::response that also takes a prepared HPACK set (http2::prepare).
//
// A handler may throw anything (decision 0096 item 19: the per-stream boundary). The
// throw is caught where the handler is called or awaited, counted (handler_failures), and
// the handler's `on_failure(const http::request_head&, const std::exception*) noexcept` is
// called if it has one; then its `failure_response(head, what, response&) noexcept`, if it
// has one, writes the answer into the emptied response, else the answer is a bare 500.
// Every response of either kind is buffered until the handler has ended, so a failure
// always comes before the stream's HEADERS: the RST_STREAM of http's "after the head" row
// has no case here (a streaming kind would bring it).
//
// One coroutine per connection reads frames, calls handlers and writes; it reads only
// when nothing can be written (decision 0048), each write under a deadline, and each read
// too unless an awaited handler is running (its own deadlines bound it, as http's).
// Memory: the connection storage (`Storage`, in the connection object); from `conn_pool`,
// which it may share with HTTP/1.1's connections, an input buffer for the connection's
// life, an output buffer while it has something to write (given back before each read
// that finds nothing to send, taken again after it), and one per request with a body (the
// body, up to limits.max_body and the buffer's size); one from `resp_pool` per response
// until it is sent; and an arena per request from the arena source (`Arenas`, as
// http::connection's): the head (method, path, authority and fields, copied out of the
// decoded list when the HEADERS arrive) and the trailers live there, with what the handler
// allocates, until the stream ends unless the handler takes it. A conn_pool buffer needs
// connection::min_full_input octets for input and response_room + 64 for output, not a
// whole frame: a frame longer than the input buffer is taken in pieces (connection.hpp,
// "Input"), and frames are written to fit the output buffer. A pool that runs dry is
// back-pressure: the connection waits for a buffer (every accept_backoff, counted in
// buffer_waits): for its first two up to idle_timeout, for its output again or a body's up
// to read_timeout. Then it closes (no_buffer), or refuses the stream (refused_no_buffer,
// REFUSED_STREAM: retryable).
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <coroutine>
#include <cstdint>
#include <cstring>
#include <exception>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/panic.hpp>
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
  // config is not valid. A server_connection whose handler's always_fields are not a
  // response field set (http::handler_fields_ok) closes the same way.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const time::duration zero{};
    return protocol.valid() && idle_timeout > zero && read_timeout > zero && write_timeout > zero &&
           linger >= zero && accept_backoff > zero && max_request_buffers > 0;
  }
};

struct server_stats {
  std::uint64_t connections = 0, requests = 0, responses = 0,
                no_buffer = 0, // connections closed for want of their input or output buffer
      buffer_waits = 0,        // pauses of a connection waiting for a conn_pool buffer
      refused_no_buffer = 0,   // streams refused: max_request_buffers, or no body buffer in time
      buffers_peak = 0,        // the most conn_pool buffers one connection held at once
      too_large = 0,           // answered 431 (fields over the limits, or the arena full)
      no_arena = 0,            // answered 503: the arena source had no arena
      body_too_large = 0,      // answered 413
      no_response_buffer = 0,  // answered 503 without a body
      oversized_heads = 0,     // responses whose fields did not fit or HTTP/2 cannot carry: 500
      invalid_status = 0,      // handler statuses outside 200-599: answered 500
      timeouts = 0, accept_errors = 0, rejected_connections = 0;
  std::uint64_t invalid_config = 0; // streams closed at once: server_config::valid() is false
  // Handlers that threw: answered by their failure_response, or a bare 500.
  std::uint64_t handler_failures = 0;
  // Awaited handlers not started for want of their task's frame: answered 503.
  std::uint64_t no_frame = 0;
  // Streams refused (REFUSED_STREAM) because every slot held a stream, some of them reset
  // while their awaited handlers were still running.
  std::uint64_t refused_no_slot = 0;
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

  // What a handler that threw left, discarded: status 500, no fields, prepared sets or
  // body (the buffer `buf` emptied). For server_connection only.
  void discard(vtr::lease& buf) noexcept {
    static_cast<http::response_fields&>(*this) = http::response_fields{};
    status = 500;
    (void)take_forwarded();
    h2_ = {};
    buf.clear(buf.headroom());
  }

private:
  prepared_view h2_{};
};

namespace detail {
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
    std::suspend_always initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    [[noreturn]] void unhandled_exception() noexcept {
      vtr::panic("http2: an exception escaped a stream's handler task");
    }
  };
  std::coroutine_handle<promise_type> handle;
};
} // namespace detail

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
                    Arenas& arenas) noexcept;
  // The source as held (detail::hold_arenas).
  server_connection(Stream& stream, Timers& timers, buffer_pool& conn_pool, buffer_pool& resp_pool,
                    Handler& handler, const server_config& cfg, server_stats& stats,
                    held arenas) noexcept;
  server_connection(const server_connection&) = delete;

  vtr::task<void> run(io::cancel_token stop);

private:
  enum class read_result : std::uint8_t { data, eof, timeout, failed };
  // The handler's call returns an awaitable (the header comment's second kind).
  static constexpr bool awaited = requires(Handler& h, const http::request& rq, response& rs) {
    { h(rq, rs) } -> http::awaited_result;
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
  };
  struct not_running {};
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
    [[no_unique_address]] std::conditional_t<awaited, running, not_running> run{};
  };

  stream_ctx* ctx(std::uint32_t id) noexcept;
  stream_ctx* new_ctx(std::uint32_t id) noexcept;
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
  // Requests the stop of every handler still running.
  void stop_handlers() noexcept;
  // A handler ended: the connection's read, when one is waiting, is canceled, so the loop
  // answers it; at the connection's end, the waiting loop is resumed instead (returned).
  std::coroutine_handle<> handler_ended() noexcept;
  struct handlers_done;

  // A handler threw (decision 0096 item 19), inside the catch: counts it, calls its
  // on_failure and failure_response when it has them, else leaves a bare 500 in `rs`.
  void handler_failed(const http::request_head& head, const std::exception* what, response& rs,
                      vtr::lease& rb) noexcept;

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
  void respond(std::uint32_t id, stream_ctx& c, response& rs, vtr::lease& rb) noexcept;
  void answer(std::uint32_t id, std::uint16_t status, stream_ctx* c, bool head_request = false,
              response* rs = nullptr, vtr::lease* body = nullptr) noexcept;
  void response_done(stream_ctx& c) noexcept;
  void fill_output() noexcept;
  static bool needs_room(const event& ev) noexcept;
  // Counts the conn_pool buffers held now into stats.buffers_peak (after each acquire).
  void note_buffers() noexcept;
  // The output buffer again after a read, waiting for one while the pool is dry (the
  // header comment, "Memory"); false (counted in no_buffer) after read_timeout or `stop`.
  vtr::task<bool> take_output(io::cancel_token stop);
  // body_wanted_'s buffer, waiting while the pool is dry; past read_timeout or on `stop`
  // its stream is refused (REFUSED_STREAM). False only when flushing the output failed.
  vtr::task<bool> take_body_buffer(io::cancel_token stop);
  // A wait for a buffer: counts it in buffer_waits and returns when to try again, after
  // accept_backoff but not past `give_up`.
  time::instant next_try(time::instant give_up) noexcept;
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
  vtr::lease in_, out_;           // out_ is empty while a read waits
  std::uint32_t body_wanted_ = 0; // a request whose body found conn_pool dry (on_request)
  std::array<stream_ctx, Storage::max_streams> ctx_{};
  // The awaited kind's wake-up: the read to cancel when a handler ends, the loop to resume
  // when it waits for the last handlers, and whether one ended since the loop last looked.
  struct waking {
    io::cancel_token stop;                // run()'s, linked into each handler's stop
    io::cancel_source* reading = nullptr; // read_more's, while it reads
    std::coroutine_handle<> waiter;       // run(), while it waits for the last handlers
    unsigned running = 0;                 // handler tasks started and not yet ended
    bool woken = false;                   // a handler ended since the loop last answered
  };
  [[no_unique_address]] std::conditional_t<awaited, waking, not_running> wake_{};
};

// --- the connection loop --------------------------------------------------------------------

namespace detail {
// The holder of `arenas`, or of a default_arenas sized from `cfg` when it is null (only
// for default_arenas).
template <class Arenas>
http::held_arenas<Arenas, default_arenas>
hold_arenas(Arenas* arenas, [[maybe_unused]] const server_config& cfg) noexcept;

// Serves a stream already counted in stats.active, and uncounts it at the end.
template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler,
          alloc::arena_source Arenas>
vtr::task<void> serve_counted(Stream stream, Timers& timers, buffer_pool& conn_pool,
                              buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                              server_stats& stats, io::cancel_token stop, Arenas* arenas);

// serve(), with every connection's arenas from `arenas`, or from a default_arenas of its
// own when that is null (only for default_arenas).
template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner, alloc::arena_source Arenas>
vtr::task<void> serve_with(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                           buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                           server_stats& stats, unsigned max_connections, io::cancel_token stop,
                           Arenas* arenas);
} // namespace detail

// Serves one accepted stream to completion, each request's arena from `arenas` (which must
// outlive the connection), or from a default_arenas of the connection's own when not given.
template <class Storage = connection_storage<>, io::byte_stream Stream, io::timer_service Timers,
          class Handler, alloc::arena_source Arenas>
vtr::task<void> serve_connection(Stream stream, Timers& timers, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop, Arenas& arenas);
template <class Storage = connection_storage<>, io::byte_stream Stream, io::timer_service Timers,
          class Handler>
vtr::task<void> serve_connection(Stream s, Timers& t, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop);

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
                      Arenas& arenas);
template <class Storage = connection_storage<>, io::stream_listener Listener,
          io::timer_service Timers, class Handler, http::spawner Spawner>
vtr::task<void> serve(Listener& l, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop);

} // namespace vtr::http2

#include <vtr/http2/detail/server_impl.hpp> // IWYU pragma: export
