// The run loop: alternates executor work and I/O polling with bounded budgets, and idles in
// the one blocking source when there is nothing to do (decision 0016).
//
// Race-free idle: the loop only blocks after a full pass in which no timer fired, no task
// ran and no source made progress. Work that arrives later can only come from the blocking
// source (kernel completions, device interrupts, virtual events), whose wait() returns as
// soon as such work exists, so nothing is ever left pending while the core sleeps.
#pragma once

#include <vtr/exec/executor.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::exec {

struct loop_config {
  std::size_t ready_budget = 64; // resumptions between I/O polls
};

// Polled sources with their own timers (protocol stacks) expose next_deadline(); the loop
// never sleeps past it.
template <class S>
void min_deadline(time::instant& d, S& s) noexcept {
  if constexpr (requires {
                  { s.next_deadline() } -> std::convertible_to<time::instant>;
                }) {
    const time::instant t = s.next_deadline();
    if (t < d)
      d = t;
  }
}

// Runs until `done()` returns true. `Blocking` provides wait(); `Polled` are additional
// non-blocking sources (protocol stacks, secondary devices).
template <class Done, io::blocking_event_source Blocking, io::event_source... Polled>
void event_loop(executor& ex, Done&& done, Blocking& blocking, Polled&... polled) {
  const loop_config cfg{};
  for (;;) {
    if (done())
      return;
    ++ex.mutable_stats().loop_iterations;
    bool progress = ex.fire_timers() > 0;
    progress |= ex.run_ready(cfg.ready_budget) > 0;
    progress |= blocking.poll();
    ((progress |= polled.poll()), ...);
    if (progress || ex.has_ready())
      continue;
    if (done())
      return;
    ++ex.mutable_stats().idle_waits;
    time::instant deadline = ex.next_timer();
    (min_deadline(deadline, polled), ...);
    blocking.wait(deadline);
  }
}

// Spawns `t` and runs the loop until it finishes.
template <io::blocking_event_source Blocking, io::event_source... Polled>
void run(executor& ex, task<void> t, Blocking& blocking, Polled&... polled) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  event_loop(ex, [&] { return hook.done; }, blocking, polled...);
}

} // namespace vtr::exec
