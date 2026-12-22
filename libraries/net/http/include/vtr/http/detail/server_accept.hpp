// The bodies of <vtr/http/server.hpp>'s serve(): its connection tasks and its admission
// (io::accept_loop's policy).
#pragma once

namespace vtr::http::detail {

// serve_with's `memory` when serve() is given none: each connection has an arena_memory of
// its own, in its frame. One in serve()'s frame would go when serve() returns (the listener
// closed), while the connections it spawned still run.
struct own_memory {};

// serve()'s connection tasks. Each frame comes from `frames` like the rest. `in` is the
// accept loop's stream, moved into the frame before the first suspension (spawner).
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
struct served {
  static vtr::task<void> run(std::allocator_arg_t, Frames& f, Stream&& in, Timers& t,
                             buffer_pool& cp, buffer_pool& rp, Handler& h, const server_config& cfg,
                             server_stats& st, alloc::arena_memory& m, io::cancel_token stop) {
    Stream s = std::move(in);
    bool refused = false;
    {
      connection<Stream, Timers, Handler, Frames> c(s, t, cp, rp, h, cfg, st, f, m);
      try {
        co_await c.run(stop);
      } catch (const vtr::out_of_space&) { // a frame the connection needed was refused
        refused = true;
      }
    }
    ended(s, st, refused);
  }
  // The end of run() and run_own(): a connection that ended on a refused frame is counted
  // and closed (decision 0124: it fails, not the server).
  static void ended(Stream& s, server_stats& st, bool refused) noexcept {
    if (refused) [[unlikely]] {
      ++st.frame_refusals;
      s.close();
    }
    --st.active;
    st.accept_gate.connection_ended();
  }
  // run(), over an arena_memory of the connection's own (pages from the default pool).
  static vtr::task<void> run_own(std::allocator_arg_t, Frames& f, Stream&& in, Timers& t,
                                 buffer_pool& cp, buffer_pool& rp, Handler& h,
                                 const server_config& cfg, server_stats& st,
                                 io::cancel_token stop) {
    Stream s = std::move(in);
    bool refused = false;
    {
      alloc::arena_memory m{};
      connection<Stream, Timers, Handler, Frames> c(s, t, cp, rp, h, cfg, st, f, m);
      try {
        co_await c.run(stop);
      } catch (const vtr::out_of_space&) { // as run()'s
        refused = true;
      }
    }
    ended(s, st, refused);
  }
  // A rejected connection's graceful close (server_config::lingering_rejections): the 503,
  // FIN, then input discarded into the reply's own buffer until the client's FIN, an error
  // or the deadline. `in` and `reply_in` are moved in as run()'s stream is.
  static vtr::task<void> reject(std::allocator_arg_t, Frames&, Stream&& in, Timers& t,
                                vtr::lease&& reply_in, const server_config& cfg, server_stats& st,
                                io::cancel_token stop) {
    Stream s = std::move(in);
    vtr::lease reply = std::move(reply_in);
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

// serve()'s admission (io::accept_policy): up to max_connections served, each in a task;
// the rest, and one whose task's frame was refused, answered with the busy 503 (written by
// the loop, under reject_timeout, or by a lingering task: server_config's
// lingering_rejections) and closed. Every reference must outlive the loop and its tasks.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, spawner Spawner,
          class Frames, class Memory>
struct serve_policy {
  using tasks = served<Stream, Timers, Handler, Frames>;
  Timers& timers;
  Spawner& sp;
  buffer_pool& conn_pool;
  buffer_pool& resp_pool;
  Handler& handler;
  const server_config& cfg;
  server_stats& stats;
  unsigned max_connections;
  Frames& frames;
  [[no_unique_address]] Memory memory; // alloc::arena_memory*, or own_memory

  // Nothing accepted when false: every connection would be closed at once.
  bool valid() const noexcept { return cfg.valid(); }
  io::accept_gate& gate() noexcept { return stats.accept_gate; }
  std::uint64_t& accept_errors() noexcept { return stats.accept_errors; }
  std::uint64_t active() const noexcept { return stats.active; }
  time::duration backoff() const noexcept { return cfg.accept_backoff; }
  time::duration reply_timeout() const noexcept { return cfg.reject_timeout; }

  io::admission admit(Stream& s, io::cancel_token stop) {
    // Admitted but here past the spawn: its frame was refused, so no lingering close.
    const bool admitted = stats.active < max_connections;
    if (admitted) {
      io::no_delay(s);
      ++stats.active;
      // A refused frame (the task's, which throws, or its starter's, which spawn reports)
      // leaves `s` here: answered as busy below, without lingering, which needs a frame too.
      bool started = false;
      try {
        if constexpr (std::is_same_v<Memory, own_memory>) {
          started =
              spawn_started(sp, tasks::run_own(std::allocator_arg, frames, std::move(s), timers,
                                               conn_pool, resp_pool, handler, cfg, stats, stop));
        } else {
          started = spawn_started(sp, tasks::run(std::allocator_arg, frames, std::move(s), timers,
                                                 conn_pool, resp_pool, handler, cfg, stats, *memory,
                                                 stop));
        }
      } catch (const vtr::out_of_space&) {
      }
      if (started)
        return {.taken = true, .reply = {}};
      --stats.active;
      ++stats.frame_refusals;
    } else {
      ++stats.rejected_connections;
    }
    // Tell the client why rather than closing without a word (RFC 9110 15.6.4). No frame is
    // needed: the loop writes it, under a short deadline.
    vtr::lease reply = busy_reply(resp_pool);
    if (!reply.empty() && !admitted && stats.rejecting < cfg.lingering_rejections) {
      ++stats.rejecting;
      bool started = false;
      try {
        started = spawn_started(sp, tasks::reject(std::allocator_arg, frames, std::move(s), timers,
                                                  std::move(reply), cfg, stats, stop));
      } catch (const vtr::out_of_space&) {
      }
      if (started)
        return {.taken = true, .reply = {}};
      --stats.rejecting;
      ++stats.frame_refusals;
    }
    // A refused lingering spawn threw before its frame existed, so `reply` (passed by
    // reference) is still ours.
    return {.taken = false, .reply = std::move(reply)}; // NOLINT(bugprone-use-after-move)
  }
};

// serve(), with every request's arena over `*memory` (alloc::arena_memory*), or over its
// connection's own (own_memory).
template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner,
          vtr::frame_allocator_source Frames, class Memory>
vtr::task<void> serve_with(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& conn_pool,
                           buffer_pool& resp_pool, Handler& handler, const server_config& cfg,
                           server_stats& stats, unsigned max_connections, io::cancel_token stop,
                           Frames& frames, Memory memory) {
  using policy =
      serve_policy<typename Listener::stream_type, Timers, Handler, Spawner, Frames, Memory>;
  return io::accept_loop(listener, timers,
                         policy{timers, sp, conn_pool, resp_pool, handler, cfg, stats,
                                max_connections, frames, memory},
                         stop);
}

} // namespace vtr::http::detail
