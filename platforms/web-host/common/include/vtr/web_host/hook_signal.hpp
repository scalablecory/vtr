// A wait a host's hook ends (address_changed, ipv6_changed): a part's task suspends in
// `wait` until the hook calls `notify` or its stop is requested, with no timer firing
// meanwhile, so an idle part takes no wakeups. The NTP part waits on one for the first DNS
// server (the lease's, or DHCPv6's) before it starts its client and pool. The task checks
// what it waits for and then waits with no suspension between, and the hooks run on the
// same core, so a notify with no task waiting has nothing to end and is dropped. One
// waiter at a time.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web_host {

// The signal (the header comment). Neither copied nor moved: a waiting task refers to it.
class hook_signal {
public:
  hook_signal() noexcept = default;
  hook_signal(const hook_signal&) = delete;
  hook_signal& operator=(const hook_signal&) = delete;

  // Ends the current wait, if a task waits (a hook: any time on the part's core).
  void notify() noexcept {
    if (waiting_ != nullptr)
      waiting_->request_cancel();
  }

  // Suspends until notify() or `stop`. The caller checks what it waits for, and `stop`,
  // after each wait.
  template <io::timer_service Timers>
  vtr::task<void> wait(Timers& timers, io::cancel_token stop) {
    io::linked_cancel_source woken(stop);
    waiting_ = &woken.source();
    // A sleep without an end: its timer is armed but never fires; notify or stop cancels it.
    co_await io::pause_until(timers, time::instant::max(), woken.token());
    waiting_ = nullptr;
  }

private:
  io::cancel_source* waiting_ = nullptr; // the waiting task's source; set and cleared by wait
};

} // namespace vtr::web_host
