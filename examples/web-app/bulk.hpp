// TCP discard (RFC 863, port 9) and character generator (RFC 864, port 19): bulk transfer
// in each direction, for interoperability, impairment and throughput tests of the
// compositions against Linux peers. A composition offers them by providing
// discard_listener() and chargen_listener() (decision 0022); the app then serves both,
// with a few sessions each, from its connection pool.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace web_app {

struct bulk_stats {
  std::uint64_t sessions = 0, rejected = 0, bytes = 0, accept_errors = 0;
  std::uint64_t timeouts = 0; // sessions ended: no progress for bulk_idle_timeout
  unsigned active = 0;
};

// A session whose read (discard) or write (chargen) makes no progress for this long is
// closed: a client that connects and goes silent, or stops reading, does not hold one of
// the few sessions forever. One timer per session.
inline constexpr vtr::time::duration bulk_idle_timeout = vtr::time::seconds(30);

// RFC 864: 72-character lines of the 95 printable ASCII characters, each line starting
// one character later than the one before.
struct chargen_pattern {
  unsigned line = 0, column = 0;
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

// Sessions take their frames from the allocator named first (the app's frame pools).
template <vtr::io::byte_stream Stream, vtr::io::timer_service Timers, class Frames>
vtr::task<void> discard_session(std::allocator_arg_t, Frames&, Stream s, Timers& t,
                                vtr::buffer_pool& pool, bulk_stats& st,
                                vtr::io::cancel_token stop) {
  for (;;) {
    vtr::lease l = pool.try_acquire();
    if (l.empty())
      break; // out of buffers: drop the session rather than stall the others
    vtr::io::linked_cancel_source src(stop);
    typename Timers::deadline dl(t, src.source(), t.now() + bulk_idle_timeout);
    if (!dl.active())
      break; // no bound on the wait: end the session rather than risk holding it
    auto r = co_await s.read(std::move(l), src.token());
    if (!r.status || *r.status == 0) {
      if (!r.status && src.token().requested() && !stop.requested())
        ++st.timeouts;
      break;
    }
    st.bytes += *r.status;
  }
  s.close();
  --st.active;
}

// Chargen hands its buffers to the stream (io::send_owned: no copy into the send buffer)
// while the pool has more than this many free, so the HTTP server keeps its share; below
// that it writes by copy and reuses the buffer at once.
inline constexpr std::uint32_t chargen_owned_reserve = 16;

template <vtr::io::byte_stream Stream, vtr::io::timer_service Timers, class Frames>
vtr::task<void> chargen_session(std::allocator_arg_t, Frames& f, Stream s, Timers& t,
                                vtr::buffer_pool& pool, bulk_stats& st,
                                vtr::io::cancel_token stop) {
  chargen_pattern p;
  for (;;) {
    vtr::lease l = pool.try_acquire();
    if (l.empty())
      break;
    p.fill(l.append(l.tailroom()));
    vtr::io::linked_cancel_source src(stop);
    typename Timers::deadline dl(t, src.source(), t.now() + bulk_idle_timeout);
    if (!dl.active())
      break;
    auto r = pool.available() >= chargen_owned_reserve
                 ? co_await vtr::io::send_owned(std::allocator_arg, f, s, std::move(l), src.token())
                 : co_await vtr::io::write_all(std::allocator_arg, f, s, std::move(l), src.token());
    if (!r.status) {
      // The peer closed (or reset) the connection, stopped reading, or we are stopping.
      if (src.token().requested() && !stop.requested())
        ++st.timeouts;
      break;
    }
    st.bytes += *r.status;
  }
  s.close();
  --st.active;
}

// A failed accept stops the loop (stop, closed listener), is retried at once (a peer that
// aborted) or is waited out for `accept_backoff` (a resource failure): never spun on.
inline constexpr vtr::time::duration accept_backoff = vtr::time::milliseconds(100);

template <vtr::io::stream_listener Listener, vtr::io::timer_service Timers, class Spawner,
          class Frames = vtr::alloc::default_pool>
vtr::task<void> serve_bulk(Listener& l, Timers& t, Spawner& sp, vtr::buffer_pool& pool,
                           bulk_stats& st, bool generate, unsigned max_sessions,
                           vtr::io::cancel_token stop, Frames& frames = vtr::default_frames) {
  while (!stop.requested()) {
    auto s = co_await l.accept(stop);
    if (!s) {
      const auto action = vtr::io::after_failed_accept(s.error());
      if (action == vtr::io::accept_action::stop)
        co_return;
      ++st.accept_errors;
      if (action == vtr::io::accept_action::back_off)
        (void)co_await vtr::io::pause_until(t, t.now() + accept_backoff, stop);
      continue;
    }
    if (st.active >= max_sessions) {
      ++st.rejected;
      s->close();
      continue;
    }
    ++st.active;
    ++st.sessions;
    if (generate)
      sp.spawn(chargen_session(std::allocator_arg, frames, std::move(*s), t, pool, st, stop));
    else
      sp.spawn(discard_session(std::allocator_arg, frames, std::move(*s), t, pool, st, stop));
  }
}

} // namespace web_app
