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

int irq_got = 0;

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
  exec::fixed_executor<16> ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  platform::idle_source idle;
  const auto start = clock.now();
  exec::run(ex, app(ex, irq), idle, irq);
  const auto elapsed = clock.now() - start;
  platform::print("ticks done in %lld ms, %llu idle waits\n",
                  static_cast<long long>(elapsed.ns / 1'000'000),
                  static_cast<unsigned long long>(ex.stats().idle_waits));
  return irq_got == 10 && elapsed >= time::milliseconds(500) && elapsed < time::milliseconds(700)
             ? 0
             : 1;
}
