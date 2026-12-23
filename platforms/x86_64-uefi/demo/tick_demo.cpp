// Phase 3 exit test: coroutine tasks print timer ticks on the serial console, driven by the
// TSC-deadline interrupt and hlt, then the VM shuts down.
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;

task<void> ticker(exec::executor& ex, const char* name, time::duration every, int n) {
  for (int i = 1; i <= n; ++i) {
    co_await ex.sleep_for(every);
    platform::print("tick %s %d at %lld ms\n", name, i,
                    static_cast<long long>(ex.now().ns / 1'000'000));
  }
}

// A "driver" waiting on interrupt line 3 and a task that raises it by self-IPI: the real
// interrupt-to-executor handoff.
task<void> irq_waiter(exec::interrupt_source& irq, int n, int* got) {
  for (int i = 0; i < n; ++i) {
    auto r = co_await irq.wait(3);
    if (r)
      ++*got;
  }
  platform::print("interrupt handoff: %d of %d delivered\n", *got, n);
}
task<void> irq_raiser(exec::executor& ex, int n) {
  for (int i = 0; i < n; ++i) {
    co_await ex.sleep_for(time::milliseconds(20));
    platform::self_interrupt(3);
  }
}

task<void> sleeper(exec::executor& ex, time::instant until) { co_await ex.sleep_until(until); }

int irq_got = 0;

// The idle source's timer, which stays armed while the deadline only moves later. What it
// holds is read from the core's block.
struct timer_cases {
  platform::tsc_clock& clock;
  exec::executor& ex;
  exec::interrupt_source& irq;
  platform::idle_source& idle;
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

  // A shot that a hypervisor delivers before its tick (here a self-IPI of the timer's vector,
  // with the register emptied) is taken for what it is: the next wait arms the timer again.
  // Without that nothing would end the wait, so the state is checked first.
  bool early_shot() {
    arm(in_ms(500));
    constexpr std::uint32_t ia32_tsc_deadline = 0x6e0, x2apic_self_ipi = 0x83f;
    const std::uint64_t interrupts = platform::interrupts_taken().timer;
    x86_64::cpu::wrmsr(ia32_tsc_deadline, 0);
    x86_64::cpu::wrmsr(x2apic_self_ipi, platform::timer_vector);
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

task<void> app(exec::executor& ex, exec::interrupt_source& irq) {
  exec::task_scope s(ex);
  s.spawn(irq_waiter(irq, 10, &irq_got));
  s.spawn(irq_raiser(ex, 10));
  s.spawn(ticker(ex, "fast", time::milliseconds(100), 5));
  s.spawn(ticker(ex, "slow", time::milliseconds(250), 2));
  co_await s.join();
}
} // namespace

int vtr::platform::app_main() noexcept {
  platform::print_boot_timing();
  platform::tsc_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  platform::idle_source idle;
  // A line raised just before the loop sleeps (its interrupt already taken): the wait
  // must return at once, not at its deadline 2 s away (M3 review M3A-7, the lost wakeup).
  irq.raise(5);
  const auto before = clock.now();
  idle.wait(before + time::seconds(2));
  const auto idle_took = clock.now() - before;
  (void)irq.poll(); // latches line 5, which nothing waits on
  platform::print("idle wait with a line pending: %lld ms\n",
                  static_cast<long long>(idle_took.ns / 1'000'000));
  timer_cases timers{clock, ex, irq, idle};
  bool timers_ok = timers.nearer_after_later();
  timers_ok = timers.early_wake() && timers_ok;
  timers_ok = timers.early_shot() && timers_ok;
  timers_ok = timers.past() && timers_ok;
  const auto start = clock.now();
  exec::run(ex, app(ex, irq), idle, irq);
  const auto elapsed = clock.now() - start;
  platform::print("ticks done in %lld ms, %llu idle waits\n",
                  static_cast<long long>(elapsed.ns / 1'000'000),
                  static_cast<unsigned long long>(ex.stats().idle_waits));
  return idle_took < time::milliseconds(100) && timers_ok && irq_got == 10 &&
                 elapsed >= time::milliseconds(500) && elapsed < time::milliseconds(700)
             ? 0
             : 1;
}
