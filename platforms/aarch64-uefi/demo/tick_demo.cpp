// The phase 3 exit test on AArch64: coroutine tasks print timer ticks, driven by the
// generic timer's interrupt and WFI; a task waits on interrupt line 3, which another raises
// through the GIC (the path a device MSI takes after the v2m frame); the entropy source
// passes its contract. Only the arch-neutral platform names are used.
#include <span>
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
  platform::entropy e;
  std::uint64_t words[4]{};
  const bool entropy_ok = e.fill(std::as_writable_bytes(std::span(words)));
  platform::print("entropy %s\n", entropy_ok ? "ok" : "FAILED");
  platform::clock clock;
  exec::fixed_executor<16> ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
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
  const auto start = clock.now();
  exec::run(ex, app(ex, irq), idle, irq);
  const auto elapsed = clock.now() - start;
  platform::print("ticks done in %lld ms, %llu idle waits\n",
                  static_cast<long long>(elapsed.ns / 1'000'000),
                  static_cast<unsigned long long>(ex.stats().idle_waits));
  // The emulator (TCG) runs the guest slower than real time between timer interrupts, so
  // the upper bound is looser than x86_64-uefi's.
  return entropy_ok && irq_got == 10 && idle_took < time::milliseconds(100) &&
                 elapsed >= time::milliseconds(500) && elapsed < time::milliseconds(1500)
             ? 0
             : 1;
}
