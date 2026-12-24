// Phase 3 exit test: coroutine tasks print timer ticks on the serial console, driven by the
// TSC-deadline interrupt and hlt, then the VM shuts down.
#include "timer_cases.hpp"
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

int irq_got = 0;

// The timer's interrupt by a self-IPI, with the register emptied: a shot that a hypervisor
// delivers before its tick.
void shoot() noexcept {
  constexpr std::uint32_t ia32_tsc_deadline = 0x6e0, x2apic_self_ipi = 0x83f;
  x86_64::cpu::wrmsr(ia32_tsc_deadline, 0);
  x86_64::cpu::wrmsr(x2apic_self_ipi, platform::timer_vector);
}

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
  demo::timer_cases<platform::tsc_clock, platform::idle_source> timers{clock, ex, irq, idle};
  bool timers_ok = timers.nearer_after_later();
  timers_ok = timers.early_wake() && timers_ok;
  timers_ok = timers.early_shot(&shoot) && timers_ok;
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
