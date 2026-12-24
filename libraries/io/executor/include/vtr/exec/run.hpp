// Runs one task to its end and gives back what it returned (decision 0243, rule 2):
//
//   const int turns = exec::run(count(knob), bus);         // without an executor
//   const int turns = exec::run(ex, count(ex, knob), bus); // with one, for a task that waits
//
// `event_loop.hpp`'s `run`, for a task that returns nothing and a source that can sleep, is
// the same loop. These take the other cases: a result, sources that cannot sleep, and
// simulated ones.
//
// - Without a source that can sleep, the loop asks again and again: a program with nothing to
//   sleep in needs no idle source of its own. A source that can sleep comes first, as in
//   `event_loop`.
// - A simulated source has a time of its own, which `run` moves: with the executor's clock,
//   or, without an executor, to what is due next, so that nothing waits in earnest. When the
//   clock is a simulated world's, give the world as the first source.
// - A task that waits for what can never come panics, where that can be known: every source
//   is simulated, none has anything due, no timer is armed and no task is ready. With one
//   real source `run` waits for good, because its interrupt may still come. A sim::world
//   knows its own future and panics too (`stalled`).
//
// An exception that leaves the task panics with its type, as in `event_loop.hpp`. Nothing is
// allocated: the task's own frame is the caller's.
#pragma once

#include <concepts>
#include <cstddef>
#include <exception>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::exec {

// A source whose time the caller moves, as the simulated bus controllers (`i2c::sim`,
// `spi::sim` and the like): next_due() is when poll() has something to do, max() for never,
// and advance_to() moves the time forward only.
template <class S>
concept simulated_source = io::event_source<S> && requires(S& s, time::instant at) {
  { s.next_due() } -> std::convertible_to<time::instant>;
  { s.advance_to(at) } -> std::same_as<void>;
};

namespace detail {

template <class S>
void move_time(S& source, time::instant to) noexcept {
  if constexpr (simulated_source<S>)
    source.advance_to(to);
}
template <class S>
void min_due(time::instant& due, S& source) noexcept {
  if constexpr (simulated_source<S>)
    if (const time::instant at = source.next_due(); at < due)
      due = at;
}

[[noreturn, gnu::cold, gnu::noinline]] inline void nothing_can_come() noexcept {
  vtr::panic("exec::run: the task waits, and nothing is due in any of its simulated sources");
}

// A polled source for event_loop: a simulated one follows the executor's clock.
template <class S>
struct followed {
  S* source;
  executor* ex;
  bool poll() noexcept {
    move_time(*source, ex->now());
    return source->poll();
  }
  [[nodiscard]] time::instant next_deadline() noexcept
    requires(simulated_source<S> || tells_deadline<S>)
  {
    if constexpr (simulated_source<S>)
      return source->next_due();
    else
      return source->next_deadline();
  }
};

// The program's source that can sleep. What waits in it moves the clock, so the simulated
// sources follow before a task runs and starts something at their time.
template <class Blocking, class Follow>
struct sleeps_in {
  Blocking* blocking;
  Follow* follow;
  bool poll() noexcept { return blocking->poll(); }
  void wait(time::instant deadline) noexcept {
    blocking->wait(deadline);
    (*follow)();
  }
  void stalled(std::size_t spawned) noexcept
    requires requires(Blocking& b) { b.stalled(std::size_t{}); }
  {
    blocking->stalled(spawned);
  }
};
// In the place of one, where there is none: the loop goes round.
template <bool AllSimulated, class Follow>
struct never_sleeps {
  Follow* follow;
  bool poll() noexcept { return false; }
  void wait(time::instant) noexcept { (*follow)(); }
  void stalled(std::size_t) noexcept
    requires AllSimulated
  {
    nothing_can_come();
  }
};

// Starts the task, which nobody awaits: its frame says when it has ended.
template <class T>
void begin(task<T>& t) noexcept {
  VTR_ASSERT(t.valid() && !t.done());
  t.handle().resume();
}
template <class T>
T result_of(task<T>& t) noexcept {
  auto& promise = t.handle().promise();
  if (promise.failure) [[unlikely]]
    vtr::detail::escaped_detached("exec::run", std::exchange(promise.failure, nullptr));
  return promise.take();
}

template <class T, class Blocking, class... Polled>
T run_sleeping(executor& ex, task<T>& t, Blocking& blocking, Polled&... polled) noexcept {
  auto follow = [&]() noexcept { (move_time(polled, ex.now()), ...); };
  follow();
  begin(t);
  sleeps_in<Blocking, decltype(follow)> idle{&blocking, &follow};
  [&](auto... sources) noexcept {
    event_loop(ex, [&] { return t.done(); }, idle, sources...);
  }(followed<Polled>{&polled, &ex}...);
  return result_of(t);
}
template <class T, class... Polled>
T run_awake(executor& ex, task<T>& t, Polled&... polled) noexcept {
  auto follow = [&]() noexcept { (move_time(polled, ex.now()), ...); };
  follow();
  begin(t);
  never_sleeps<(simulated_source<Polled> && ...), decltype(follow)> idle{&follow};
  [&](auto... sources) noexcept {
    event_loop(ex, [&] { return t.done(); }, idle, sources...);
  }(followed<Polled>{&polled, &ex}...);
  return result_of(t);
}

} // namespace detail

// Without an executor: for a task that waits for its sources alone. A task that sleeps or has
// a limit needs a clock, and so an executor.
template <class T, io::event_source... Sources>
T run(task<T> t, Sources&... sources) noexcept {
  detail::begin(t);
  while (!t.done()) {
    bool progress = false;
    ((progress |= sources.poll()), ...);
    if (progress)
      continue;
    time::instant next = time::instant::max();
    (detail::min_due(next, sources), ...);
    if (next != time::instant::max())
      (detail::move_time(sources, next), ...);
    else if constexpr ((simulated_source<Sources> && ...))
      detail::nothing_can_come();
  }
  return detail::result_of(t);
}

// With an executor, whose clock the task may sleep on. Spawned tasks run beside it, and may
// be left when it returns: `drain` ends them.
template <class T, io::event_source... Sources>
T run(executor& ex, task<T> t, Sources&... sources) noexcept {
  return detail::run_awake(ex, t, sources...);
}
template <class T, io::blocking_event_source Blocking, io::event_source... Polled>
T run(executor& ex, task<T> t, Blocking& blocking, Polled&... polled) noexcept {
  return detail::run_sleeping(ex, t, blocking, polled...);
}
// A task without a result, over simulated sources beside one that can sleep: more
// constrained than event_loop.hpp's, which would leave their time standing.
template <io::blocking_event_source Blocking, io::event_source... Polled>
  requires(simulated_source<Polled> || ...)
void run(executor& ex, task<void> t, Blocking& blocking, Polled&... polled) noexcept {
  detail::run_sleeping(ex, t, blocking, polled...);
}

} // namespace vtr::exec
