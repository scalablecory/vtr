// The run loop: alternates executor work and I/O polling with bounded budgets, and idles in
// the one blocking source when there is nothing to do (decision 0016).
//
// Race-free idle: the loop only blocks after a full pass in which no timer fired, no task
// ran and no source made progress. Work that arrives later can only come from the blocking
// source (kernel completions, device interrupts, virtual events), whose wait() returns as
// soon as such work exists, so nothing is ever left pending while the core sleeps.
#pragma once

#include <concepts>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::exec {

// Pass one to event_loop or run to tune the loop; the overloads without it use these
// defaults.
struct loop_config {
  // Resumptions between I/O polls (at least 1). Smaller polls devices sooner under load
  // (lower receive latency); larger runs more tasks per poll (less polling overhead).
  std::size_t ready_budget = 64;
};

// Polled sources with their own timers (protocol stacks) expose next_deadline(); the loop
// never sleeps past it.
template <class S>
concept tells_deadline = requires(S& s) {
  { s.next_deadline() } -> std::convertible_to<time::instant>;
};
template <class S>
void min_deadline(time::instant& d, S& s) noexcept {
  if constexpr (tells_deadline<S>) {
    const time::instant t = s.next_deadline();
    if (t < d)
      d = t;
  }
}

// A source whose time the caller moves, as the simulated bus controllers (`i2c::sim`,
// `spi::sim` and the like): next_due() is when poll() has something to do, max() for never,
// and advance_to() moves the time forward only. run.hpp's `run` moves it. The loop here does
// not, and would leave its time standing, so the `run` below does not take one.
template <class S>
concept simulated_source = io::event_source<S> && requires(S& s, time::instant at) {
  { s.next_due() } -> std::convertible_to<time::instant>;
  { s.advance_to(at) } -> std::same_as<void>;
};

// Runs until `done()` returns true. `Blocking` provides wait(); `Polled` are additional
// non-blocking sources (protocol stacks, secondary devices).
//
// The loop, run and drain are `noexcept` (decision 0096 item 6): nothing a task throws
// reaches them (an exception that leaves a spawned or run task panics, naming it), and a
// source's poll or wait, a timer callback or `done` that throws ends in std::terminate,
// the platform's panic. So the loop needs no landing pad.
//
// A blocking source that knows its whole future (sim::world) may have stalled(spawned): the
// loop calls it before a wait with no deadline, and it panics if nothing can happen any more,
// where a real source would sleep for good. Not called beside a polled source without
// next_deadline(), whose work the loop cannot foresee.
template <class Done, io::blocking_event_source Blocking, io::event_source... Polled>
void event_loop(executor& ex, const loop_config& cfg, Done&& done, Blocking& blocking,
                Polled&... polled) noexcept {
  VTR_ASSERT(cfg.ready_budget > 0); // 0 would never run a task: a spin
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
    if constexpr (requires { blocking.stalled(ex.stats().live_tasks); } &&
                  (tells_deadline<Polled> && ...))
      if (deadline == time::instant::max())
        blocking.stalled(ex.stats().live_tasks);
    blocking.wait(deadline);
  }
}

template <class Done, io::blocking_event_source Blocking, io::event_source... Polled>
  requires(!std::same_as<std::remove_cvref_t<Done>, loop_config>)
void event_loop(executor& ex, Done&& done, Blocking& blocking, Polled&... polled) noexcept {
  event_loop(ex, loop_config{}, std::forward<Done>(done), blocking, polled...);
}

// Starts `t` and runs the loop until it finishes. An exception that leaves `t` panics
// ("exception escaped the detached task exec::run (TYPE)"): it cannot pass the loop, which
// is `noexcept`.
// Throws: out_of_space (no_space) when there is no memory to start `t` (its starter's frame,
// from the default frame allocator): `t` is destroyed unstarted and the loop never runs.
template <io::blocking_event_source Blocking, io::event_source... Polled>
  requires(!simulated_source<Polled> && ...)
void run(executor& ex, const loop_config& cfg, task<void> t, Blocking& blocking,
         Polled&... polled) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  if (!start_detached(std::move(t), &hook, "exec::run")) [[unlikely]]
    raise<out_of_space>(errc::no_space);
  event_loop(ex, cfg, [&] { return hook.done; }, blocking, polled...);
}
template <io::blocking_event_source Blocking, io::event_source... Polled>
  requires(!simulated_source<Polled> && ...)
void run(executor& ex, task<void> t, Blocking& blocking, Polled&... polled) {
  run(ex, loop_config{}, std::move(t), blocking, polled...);
}

// Runs the loop until no spawned task is left. run() returns when its task finishes,
// with spawned tasks possibly still suspended on I/O or timers; destroying the executor
// or an event source under them resumes them into freed memory (an I/O backend's
// destructor cancels and completes what is pending). Request the stop those tasks
// observe, then drain, then tear down. Returns at once if nothing is live.
// "Spawned" means executor::spawn: stats().live_tasks counts only those. A task_scope's
// children are not counted; they are covered when the scope's owner is a spawned task,
// which joins the scope before it ends. A scope owned outside any spawned task (by
// run()'s task, which must join it before returning, or by a caller's object) is joined,
// not drained.
template <io::blocking_event_source Blocking, io::event_source... Polled>
void drain(executor& ex, Blocking& blocking, Polled&... polled) noexcept {
  event_loop(ex, loop_config{}, [&] { return ex.stats().live_tasks == 0; }, blocking, polled...);
}

} // namespace vtr::exec
