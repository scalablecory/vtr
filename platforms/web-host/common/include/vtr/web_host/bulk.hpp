// TCP discard (RFC 863, port 9) and character generator (RFC 864, port 19): bulk transfer
// in each direction, for interoperability, impairment and throughput tests against Linux
// peers (decision 0022). The host serves them for an application that passes
// web::test_services (native_test_services.hpp); examples/web-app's compositions that are
// not on a host serve them from its app.hpp. A few sessions each, their buffers from the
// connection pool.
#pragma once

#include <cstdint>
#include <span>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/accept_gate.hpp>
#include <vtr/io/accept_loop.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::web_host {

// One service's counters.
struct bulk_stats {
  std::uint64_t sessions = 0, rejected = 0, bytes = 0, accept_errors = 0;
  std::uint64_t timeouts = 0;       // sessions ended: no progress for bulk_idle_timeout
  std::uint64_t frame_refusals = 0; // accepted, closed: the session's frame was refused
  unsigned active = 0;              // sessions open now: serve_bulk counts up, a session down
  io::accept_gate accept_gate;      // serve_bulk's failure path; each session's end wakes it
};

// A session whose read (discard) or write (chargen) makes no progress for this long is
// closed: a client that connects and goes silent, or stops reading, does not hold one of
// the few sessions forever. One timer per session.
inline constexpr time::duration bulk_idle_timeout = time::seconds(30);

// RFC 864: 72-character lines of the 95 printable ASCII characters, each line starting
// one character later than the one before.
struct chargen_pattern {
  unsigned line = 0, column = 0; // where the next byte falls; fill advances both
  void fill(std::span<std::byte> out) noexcept {
    for (auto& b : out) {
      if (column == 72) {
        b = std::byte{'\r'};
        ++column;
      } else if (column == 73) {
        b = std::byte{'\n'};
        column = 0;
        line = (line + 1) % 95;
      } else {
        b = static_cast<std::byte>(' ' + (line + column) % 95);
        ++column;
      }
    }
  }
};

// Sessions take their frames from the allocator named first (the composition's).
template <io::byte_stream Stream, io::timer_service Timers, class Frames>
vtr::task<void> discard_session(std::allocator_arg_t, Frames&, Stream stream, Timers& timers,
                                buffer_pool& pool, bulk_stats& st, io::cancel_token stop) {
  for (;;) {
    lease buffer = pool.try_acquire();
    if (buffer.empty())
      break; // out of buffers: drop the session rather than stall the others
    io::linked_cancel_source src(stop);
    typename Timers::deadline dl(timers, src.source(), timers.now() + bulk_idle_timeout);
    auto r = co_await stream.read(std::move(buffer), src.token());
    if (!r.status || *r.status == 0) {
      if (!r.status && src.token().requested() && !stop.requested())
        ++st.timeouts;
      break;
    }
    st.bytes += *r.status;
  }
  stream.close();
  --st.active;
  st.accept_gate.connection_ended();
}

// Chargen hands its buffers to the stream (io::send_owned: no copy into the send buffer)
// while the pool has more than this many free, so the HTTP server keeps its share; below
// that it writes by copy and reuses the buffer at once.
inline constexpr std::uint32_t chargen_owned_reserve = 16;

template <io::byte_stream Stream, io::timer_service Timers, class Frames>
vtr::task<void> chargen_session(std::allocator_arg_t, Frames& frames, Stream stream, Timers& timers,
                                buffer_pool& pool, bulk_stats& st, io::cancel_token stop) {
  chargen_pattern p;
  for (;;) {
    lease buffer = pool.try_acquire();
    if (buffer.empty())
      break;
    p.fill(buffer.append(buffer.tailroom()));
    io::linked_cancel_source src(stop);
    typename Timers::deadline dl(timers, src.source(), timers.now() + bulk_idle_timeout);
    auto r = pool.available() >= chargen_owned_reserve
                 ? co_await io::send_owned(std::allocator_arg, frames, stream, std::move(buffer),
                                           src.token())
                 : co_await io::write_all(std::allocator_arg, frames, stream, std::move(buffer),
                                          src.token());
    if (!r.status) {
      // The peer closed (or reset) the connection, stopped reading, or we are stopping.
      if (src.token().requested() && !stop.requested())
        ++st.timeouts;
      break;
    }
    st.bytes += *r.status;
  }
  stream.close();
  --st.active;
  st.accept_gate.connection_ended();
}

// A failed accept stops the loop (stop, closed listener), is retried at once (a peer that
// aborted), waits for a session's end (no descriptor free) or is waited out for
// `accept_backoff` (memory): never spun on (io::accept_gate).
inline constexpr time::duration accept_backoff = time::milliseconds(100);

// serve_bulk's admission (io::accept_policy): `max_sessions` at once, each in a task; the
// rest closed at once and counted (rejected), and one whose session's frame was refused
// (frame_refusals). Every reference must outlive the loop and its sessions.
template <io::byte_stream Stream, io::timer_service Timers, class Spawner, class Frames>
struct bulk_policy {
  Timers& timers;
  Spawner& sp;
  buffer_pool& pool;
  bulk_stats& st;
  bool generate; // chargen, else discard
  unsigned max_sessions;
  Frames& frames;

  io::accept_gate& gate() noexcept { return st.accept_gate; }
  std::uint64_t& accept_errors() noexcept { return st.accept_errors; }
  std::uint64_t active() const noexcept { return st.active; }
  time::duration backoff() const noexcept { return accept_backoff; }

  [[gnu::always_inline]] bool admit(Stream& accepted, io::cancel_token stop) {
    if (st.active >= max_sessions) {
      ++st.rejected;
      return false;
    }
    ++st.active;
    ++st.sessions;
    // A refused frame closes the stream: it was moved into the session's parameter.
    bool started = false;
    try {
      if (generate)
        started =
            http::spawn_started(sp, chargen_session(std::allocator_arg, frames, std::move(accepted),
                                                    timers, pool, st, stop));
      else
        started =
            http::spawn_started(sp, discard_session(std::allocator_arg, frames, std::move(accepted),
                                                    timers, pool, st, stop));
    } catch (const vtr::out_of_space&) {
    }
    if (started)
      return true;
    --st.active;
    ++st.frame_refusals;
    return false;
  }
};

// Serves discard (`generate` false) or chargen on `listener` until `stop`, `max_sessions`
// at once; a connection past them is closed at once and counted (rejected), and one whose
// session's frame was refused (out of memory, decision 0124) closed and counted
// (frame_refusals).
template <io::stream_listener Listener, io::timer_service Timers, class Spawner,
          class Frames = alloc::default_pool>
vtr::task<void> serve_bulk(Listener& listener, Timers& timers, Spawner& sp, buffer_pool& pool,
                           bulk_stats& st, bool generate, unsigned max_sessions,
                           io::cancel_token stop, Frames& frames = vtr::default_frames) {
  using policy = bulk_policy<typename Listener::stream_type, Timers, Spawner, Frames>;
  // A coroutine of its own, the loop awaited at one call site: callers await serve_bulk
  // (when_all), so both frames go into theirs.
  co_await io::accept_loop(listener, timers,
                           policy{timers, sp, pool, st, generate, max_sessions, frames}, stop);
}

} // namespace vtr::web_host
