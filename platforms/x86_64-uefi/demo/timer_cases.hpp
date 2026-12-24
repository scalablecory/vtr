// What an idle source must do whose timer stays armed while the deadline only moves later
// (vtr/x86_64/deadline.hpp), in a booted guest: for tick_demo and hyperv_timer_demo, whose
// timers differ. What the timer holds is read from the core's block.
#pragma once

#include <cstdint>
#include <vtr/exec/event_loop.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace demo {
using namespace vtr;

inline task<void> sleeper(exec::executor& ex, time::instant until) {
  co_await ex.sleep_until(until);
}

// All of them live as long as the object; `irq` is the core's interrupt sink.
template <class Clock, class Idle>
struct timer_cases {
  Clock& clock;
  exec::executor& ex;
  exec::interrupt_source& irq;
  Idle& idle;
  volatile std::uint64_t& armed = x86_64::detail::this_core_block()->timer_armed;

  time::instant in_ms(int ms) const { return clock.now() + time::milliseconds(ms); }
  // Arms by `deadline` without halting: a raised line ends the wait at once.
  void arm(time::instant deadline) {
    irq.raise(5);
    idle.wait(deadline);
    (void)irq.poll();
  }

  // A deadline that moved later writes nothing; a nearer one after it is met, not slept past.
  bool nearer_after_later() {
    arm(in_ms(300));
    const std::uint64_t first = armed;
    arm(in_ms(900));
    const bool kept = first != 0 && armed == first;
    const auto deadline = in_ms(30);
    idle.wait(deadline);
    const auto late = clock.now() - deadline;
    const bool met = late >= time::duration{} && late < time::milliseconds(100);
    platform::print("timer: kept %d, nearer deadline met %d, %lld us late\n", kept, met,
                    static_cast<long long>(late.ns / 1000));
    return kept && met;
  }

  // The tick left armed wakes the core with no timer due: nothing runs early, and the wait
  // after it writes again.
  bool early_wake() {
    const std::uint64_t interrupts = platform::interrupts_taken().timer;
    arm(in_ms(20));
    const auto due = in_ms(60);
    exec::run(ex, sleeper(ex, due), idle, irq);
    const auto late = clock.now() - due;
    const std::uint64_t taken = platform::interrupts_taken().timer - interrupts;
    const bool ok = late >= time::duration{} && late < time::milliseconds(100) && taken == 2;
    platform::print("timer: early wake %d, %llu interrupts, %lld us late\n", ok,
                    static_cast<unsigned long long>(taken), static_cast<long long>(late.ns / 1000));
    return ok;
  }

  // A shot delivered before its tick is taken for what it is: the next wait arms the timer
  // again. `shoot()` has the timer interrupt now and leaves it empty, behind the idle
  // source's back. Without a new write nothing would end the wait, so the state is checked
  // first.
  template <class Shoot>
  bool early_shot(Shoot shoot) {
    arm(in_ms(500));
    const std::uint64_t interrupts = platform::interrupts_taken().timer;
    shoot();
    const auto bound = in_ms(100);
    while (platform::interrupts_taken().timer == interrupts && clock.now() < bound)
      x86_64::cpu::pause();
    bool ok = platform::interrupts_taken().timer == interrupts + 1 && armed == 0;
    if (ok) {
      const auto deadline = in_ms(20);
      idle.wait(deadline);
      ok = clock.now() >= deadline;
    }
    platform::print("timer: early shot %d\n", ok);
    return ok;
  }

  // Deadlines already past: the shot is taken before the core could halt, each time.
  bool past() {
    const auto before = clock.now();
    for (int i = 0; i < 100; ++i)
      idle.wait(clock.now() - time::milliseconds(1));
    const auto took = clock.now() - before;
    platform::print("timer: 100 past deadlines in %lld us\n",
                    static_cast<long long>(took.ns / 1000));
    return took < time::milliseconds(100);
  }
};

} // namespace demo
