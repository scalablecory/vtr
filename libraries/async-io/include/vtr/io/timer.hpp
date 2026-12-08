// Timer service: what protocol clients (DHCP, mDNS) need from a scheduler, so they stay
// independent of the executor. exec::executor satisfies it.
//   now(): current time on the service's clock
//   sleep_until(at, token): awaiter completing with success at `at`, or error::canceled
//   deadline(service, source, at): RAII object that cancels `source` at `at`; active()
//     is false when it could not be armed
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
// at once. Returns false when the wait was not timed, for the caller to count.
template <timer_service T>
vtr::task<bool> pause_until(T& t, time::instant at, cancel_token tok) {
  auto r = co_await t.sleep_until(at, tok);
  if (r || r.error() != error::no_buffer_space)
    co_return true;
  if constexpr (requires { t.yield(); })
    co_await t.yield();
  co_return false;
}

} // namespace vtr::io
