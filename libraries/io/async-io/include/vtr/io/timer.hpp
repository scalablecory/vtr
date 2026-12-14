// Timer service: what protocol clients (DHCP, mDNS) need from a scheduler, so they stay
// independent of the executor. exec::executor satisfies it.
//   now(): current time on the service's clock
//   sleep_until(at, token): awaiter completing with success at `at`, or error::canceled
//   deadline(service, source, at): RAII object that cancels `source` at `at`
// Arming a timer cannot fail (decision 0093): a sleep always waits and a deadline always
// bounds what it guards. pause_until below is the wait after a failure.
// Under decision 0096 item 4 nothing here throws: a sleep's outcome is success or canceled
// (4.5), now() is noexcept (item 15: read from completion callbacks), and a deadline's
// constructor and destructor cannot fail. The clocks behind it (vtr::time::clock, in the
// time library) are the same: now() is noexcept and has no failure. A memory provider
// (the allocators library) returns its empty form when it is exhausted (4.4: the caller
// waits or sheds load); only 13i's operator new throws, std::bad_alloc.
#pragma once

#include <concepts>
#include <coroutine>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::io {

template <class T>
concept timer_service = requires(T& t, time::instant at, cancel_token tok, cancel_source& src) {
  { t.now() } -> std::same_as<time::instant>;
  { t.sleep_until(at, tok) } -> awaiter_of<outcome<void>>;
  typename T::deadline;
  requires std::constructible_from<typename T::deadline, T&, cancel_source&, time::instant>;
};

// The awaiter pause_until returns: the service's sleep with its result dropped.
template <class Sleep>
struct pause_awaiter {
  Sleep sleep;
  bool await_ready() noexcept { return sleep.await_ready(); }
  template <class Promise>
  auto await_suspend(std::coroutine_handle<Promise> h) noexcept {
    return sleep.await_suspend(h);
  }
  void await_resume() noexcept { (void)sleep.await_resume(); }
};

// Waits until `at` after a failure, since a failure is not a timeout and retrying it at
// once spins a single core: every retry loop (accept, receive, send, acquire, a periodic
// poll) suspends here on each failure. It ends at `at` or on cancellation; the caller
// checks its token. No frame of its own: it is the service's sleep awaiter. (It replaced
// backoff_until and the yield-once fallback, which existed only for a timer that could
// not be armed; decision 0093.)
template <timer_service T>
auto pause_until(T& t, time::instant at, cancel_token tok) noexcept {
  return pause_awaiter<decltype(t.sleep_until(at, tok))>{t.sleep_until(at, tok)};
}

} // namespace vtr::io
