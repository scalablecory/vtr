// The serving side of server.hpp: serve_connection and serve, a connection's task around
// server_connection, and serve()'s admission into the accept loop. Part of server.hpp,
// which includes it after server_impl.hpp; included first, it includes server.hpp.
#pragma once

#include <vtr/http2/server.hpp> // IWYU pragma: keep

namespace vtr::http2 {

namespace detail {

template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_counted(Stream stream, Timers& timers, buffer_pool& conn_pool,
                              buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                              server_stats& stats, io::cancel_token stop,
                              alloc::arena_memory& memory) {
  bool refused = false;
  {
    server_connection<Stream, Timers, Handler, Storage> c(stream, timers, conn_pool, resp_pool,
                                                          handler, cfg, stats, memory);
    try {
      co_await c.run(stop);
    } catch (const vtr::out_of_space&) { // a frame the connection needed was refused
      refused = true;
    }
  }
  if (refused) [[unlikely]] {
    ++stats.frame_refusals;
    stream.close();
  }
  --stats.active;
  stats.accept_gate.connection_ended();
}

template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_counted_own(Stream stream, Timers& timers, buffer_pool& conn_pool,
                                  buffer_pool& resp_pool, Handler& handler,
                                  const server_config& cfg, server_stats& stats,
                                  io::cancel_token stop) {
  alloc::arena_memory memory{};
  co_await serve_counted<Storage>(std::move(stream), timers, conn_pool, resp_pool, handler, cfg,
                                  stats, stop, memory);
}

// serve_counted for serve_with: the accept loop's stream by reference, moved into the frame
// before the first suspension (http::spawner), so a refused frame leaves it with the loop.
// `memory` is the connection's own when null. Mirrors serve_counted: change both. `in` is
// always an rvalue (the loop moves its stream in), so the forward below is a move.
template <class Storage, class Frames, io::byte_stream Stream, io::timer_service Timers,
          class Handler>
vtr::task<void> serve_accepted(std::allocator_arg_t, Frames&, Stream&& in, Timers& timers,
                               buffer_pool& conn_pool, buffer_pool& resp_pool, Handler& handler,
                               const server_config& cfg, server_stats& stats, io::cancel_token stop,
                               alloc::arena_memory* memory) {
  Stream stream = std::forward<Stream>(in);
  bool refused = false;
  {
    alloc::arena_memory own{};
    server_connection<Stream, Timers, Handler, Storage> c(
        stream, timers, conn_pool, resp_pool, handler, cfg, stats, memory ? *memory : own);
    try {
      co_await c.run(stop);
    } catch (const vtr::out_of_space&) { // a frame the connection needed was refused
      refused = true;
    }
  }
  if (refused) [[unlikely]] {
    ++stats.frame_refusals;
    stream.close();
  }
  --stats.active;
  stats.accept_gate.connection_ended();
}

// serve()'s admission (io::accept_policy): up to max_connections served, each in a task;
// the rest closed at once and counted (rejected_connections), and one whose task's frame
// was refused too (frame_refusals): no frame, no preface, no GOAWAY. Every reference must
// outlive the loop and its tasks.
template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler,
          http::spawner Spawner, class Memory, class Frames>
struct serve_policy {
  Timers& timers;
  Spawner& sp;
  buffer_pool& conn_pool;
  buffer_pool& resp_pool;
  Handler& handler;
  const server_config& cfg;
  server_stats& stats;
  unsigned max_connections;
  [[no_unique_address]] Memory memory; // alloc::arena_memory*, or own_memory
  Frames& frames;

  // Nothing accepted when false: every connection would be closed at once.
  bool valid() const noexcept { return cfg.valid(); }
  io::accept_gate& gate() noexcept { return stats.accept_gate; }
  std::uint64_t& accept_errors() noexcept { return stats.accept_errors; }
  std::uint64_t active() const noexcept { return stats.active; }
  time::duration backoff() const noexcept { return cfg.accept_backoff; }

  [[gnu::always_inline]] bool admit(Stream& s, io::cancel_token stop) {
    if (stats.active >= max_connections) {
      ++stats.rejected_connections;
      return false;
    }
    io::no_delay(s);
    ++stats.active;
    alloc::arena_memory* shared = nullptr;
    if constexpr (!std::is_same_v<Memory, own_memory>)
      shared = memory;
    // A refused frame (the task's, which throws, or its starter's, which spawn reports)
    // leaves the stream here, for the loop to close.
    bool started = false;
    try {
      started = http::spawn_started(
          sp, serve_accepted<Storage>(std::allocator_arg, frames, std::move(s), timers, conn_pool,
                                      resp_pool, handler, cfg, stats, stop, shared));
    } catch (const vtr::out_of_space&) {
    }
    if (started)
      return true;
    --stats.active;
    ++stats.frame_refusals;
    return false;
  }
};

template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner, class Memory, class Frames>
vtr::task<void> serve_with(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                           buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                           server_stats& stats, unsigned max_connections, io::cancel_token stop,
                           Memory memory, Frames& frames) {
  using policy = serve_policy<Storage, typename Listener::stream_type, Timers, Handler, Spawner,
                              Memory, Frames>;
  return io::accept_loop(listener, timers,
                         policy{timers, sp, conn_pool, resp_pool, handler, cfg, stats,
                                max_connections, memory, frames},
                         stop);
}

} // namespace detail

template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_connection(Stream stream, Timers& timers, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop,
                                 alloc::arena_memory& memory) {
  ++stats.active;
  return detail::serve_counted<Storage>(std::move(stream), timers, conn_pool, resp_pool, handler,
                                        cfg, stats, stop, memory);
}

template <class Storage, io::byte_stream Stream, io::timer_service Timers, class Handler>
vtr::task<void> serve_connection(Stream s, Timers& t, buffer_pool& conn_pool,
                                 buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                                 server_stats& stats, io::cancel_token stop) {
  ++stats.active;
  return detail::serve_counted_own<Storage>(std::move(s), t, conn_pool, resp_pool, h, cfg, stats,
                                            stop);
}

template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner>
vtr::task<void> serve(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      alloc::arena_memory& memory) {
  return detail::serve_with<Storage>(listener, timers, sp, conn_pool, resp_pool, handler, cfg,
                                     stats, max_connections, stop, &memory, vtr::default_frames);
}

template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner>
vtr::task<void> serve(Listener& listener, Timers& t, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& h, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop) {
  return detail::serve_with<Storage>(listener, t, sp, conn_pool, resp_pool, h, cfg, stats,
                                     max_connections, stop, detail::own_memory{},
                                     vtr::default_frames);
}

template <class Storage, io::stream_listener Listener, io::timer_service Timers, class Handler,
          http::spawner Spawner, vtr::frame_allocator_source Frames>
vtr::task<void> serve(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                      server_stats& stats, unsigned max_connections, io::cancel_token stop,
                      Frames& frames) {
  return detail::serve_with<Storage>(listener, timers, sp, conn_pool, resp_pool, handler, cfg,
                                     stats, max_connections, stop, detail::own_memory{}, frames);
}

} // namespace vtr::http2
