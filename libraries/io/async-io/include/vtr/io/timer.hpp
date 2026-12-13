// Timer service: what protocol clients (DHCP, mDNS) need from a scheduler, so they stay
// independent of the executor. exec::executor satisfies it.
//   now(): current time on the service's clock
//   sleep_until(at, token): awaiter completing with success at `at`, or error::canceled
//   deadline(service, source, at): RAII object that cancels `source` at `at`; active()
//     is false when it could not be armed
// and the waits built on it: pause_until (a wait after a failure that yields once when no
// timer can be armed) and backoff_until (one that suspends until a timer can be armed:
// for loops that never end on their own).
#pragma once

#include <concepts>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::io {

template <class T>
concept timer_service = requires(T& t, time::instant at, cancel_token tok, cancel_source& src) {
  { t.now() } -> std::same_as<time::instant>;
  { t.sleep_until(at, tok) } -> awaiter_of<result<void>>;
  typename T::deadline;
  requires std::constructible_from<typename T::deadline, T&, cancel_source&, time::instant>;
  // Whether the deadline was armed: false when the service had no room for it, and the
  // caller must not rely on it (fail the operation, or wait without a time limit knowingly).
  requires requires(const typename T::deadline& d) {
    { d.active() } -> std::convertible_to<bool>;
  };
};

// Waits until `at` after a failure, since a failure is not a timeout and retrying it at once
// spins a single core. If no timer can be armed (the service's heap is full) the wait
// cannot be timed: a service that can yield (exec::executor) yields once, so the caller's
// retry loop still lets other work run and free what it lacks; one that cannot returns
// at once. Returns false when the wait was not timed, for the caller to count. A caller
// that retries at once after an untimed wait must itself stop at that (DHCP sends nothing
// until a wait is timed again, a DNS lookup fails, NTP's run ends); a loop that cannot,
// a periodic poll or a check, waits with backoff_until below.
template <timer_service T>
vtr::task<bool> pause_until(T& t, time::instant at, cancel_token tok) {
  auto r = co_await t.sleep_until(at, tok);
  if (r || r.error() != error::no_buffer_space)
    co_return true;
  if constexpr (requires { t.yield(); })
    co_await t.yield();
  co_return false;
}

// A timer service that can also suspend until it has room for a timer (exec::executor's
// wait_timer_room): completing with success once a timer fired or was disarmed, or with
// error::canceled.
template <class T>
concept timer_room_service = timer_service<T> && requires(T& t, cancel_token tok) {
  { t.wait_timer_room(tok) } -> awaiter_of<result<void>>;
};

// Waits until `at` for a loop that runs for as long as its owner does (a periodic poll,
// a check, the retry after a failure) and so must not spin while no timer can be armed.
// pause_until yields once then: a loop calling it again at once runs as fast as the core
// does for as long as the heap stays full. Here a refused timer suspends the caller on
// the service's room instead (it resumes when a timer leaves the heap), then arms again
// for what is left of the wait. The wait may so end later than `at`: when the first
// timer leaves the full heap. Returns false if an arm was refused (for the caller to
// count), true otherwise, cancellation included.
template <timer_room_service T>
vtr::task<bool> backoff_until(T& t, time::instant at, cancel_token tok) {
  bool timed = true;
  for (;;) {
    auto r = co_await t.sleep_until(at, tok);
    if (r || r.error() != error::no_buffer_space)
      co_return timed;
    timed = false;
    if (!co_await t.wait_timer_room(tok))
      co_return false;
  }
}

} // namespace vtr::io
