// The constrained profile's exit test on RV32 (the Cortex-M one's, platforms/mps2-an505):
// with no heap and no MMU, coroutine tasks sleep on the machine timer, a task waits on
// interrupt line 3 which another raises through the machine software interrupt, and every
// frame comes from the default pool over the platform's page region and goes back to it;
// the region is all the RAM link.ld leaves free. With VTR_DEMO_OVERFLOW a runaway recursion
// must end in the stack guard's access fault, and with VTR_DEMO_FRAMES a composition
// needing more frames than the region holds must end in a panic, not in memory corruption.
#include <bit>
#include <vtr/allocators/pages.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/platform/platform.hpp>

extern std::uint32_t __bss_end[], __stack_guard[], __stack_bottom[]; // link.ld

namespace {
using namespace vtr;

int ticks_seen = 0;
task<void> ticker(exec::executor& ex, const char* name, time::duration every, int n) {
  for (int i = 1; i <= n; ++i) {
    co_await ex.sleep_for(every);
    ++ticks_seen;
    platform::print("tick %s %d at %lld ms\n", name, i,
                    static_cast<long long>(ex.now().ns / 1'000'000));
  }
}

int irq_got = 0;
task<void> irq_waiter(exec::interrupt_source& irq, int n) {
  for (int i = 0; i < n; ++i)
    if (co_await irq.wait(3))
      ++irq_got;
  platform::print("interrupt handoff: %d of %d delivered\n", irq_got, n);
}
task<void> irq_raiser(exec::executor& ex, int n) {
  for (int i = 0; i < n; ++i) {
    co_await ex.sleep_for(time::milliseconds(20));
    platform::self_interrupt(3);
  }
}

// The RAM between .bss and the stack's guard, by link.ld's symbols for the sections
// themselves, not the system pages' own.
std::size_t free_ram_bytes() noexcept {
  return static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(__stack_guard) -
                                  reinterpret_cast<std::uintptr_t>(__bss_end));
}

// What the page heap may hold back from the free RAM after a run: the page lost to aligning
// the region, its side table's page, the default pool's state and the arena chunks the pool
// keeps (two of VTR_ALLOC_CPU_CHUNK_BYTES).
constexpr std::size_t pages_overhead_bytes = 64 * 1024;

// The system pages are the free RAM (decision 0113 item 6), as in mps2-an505's demo: the
// region is every byte from the end of .bss to the stack's guard, and the page heap hands
// out all of it but its overhead, largest runs first (a run is never split, so the pages
// skipped to align one are found at smaller sizes). Run last: the pages taken are not
// given back.
bool pages_are_free_ram() noexcept {
  const std::size_t free_ram = free_ram_bytes();
  std::size_t taken = 0;
  for (std::size_t run = std::bit_floor(free_ram); run >= alloc::pages::page_size(); run /= 2)
    while (alloc::pages::allocate(run) != nullptr)
      taken += run;
  platform::print("system pages: %u bytes of %u free, %u taken after the run\n",
                  static_cast<unsigned>(platform::frame_pool_bytes()),
                  static_cast<unsigned>(free_ram), static_cast<unsigned>(taken));
  return platform::frame_pool_bytes() == free_ram && taken <= free_ram &&
         free_ram - taken <= pages_overhead_bytes;
}

#ifdef VTR_DEMO_FRAMES
// A chain of awaits deeper than the page region has room for, all alive at once (one timer
// at the bottom): the allocation that does not fit throws out_of_space, which nothing here
// catches, so the run ends in the panic of an exception that leaves its task. Each frame
// takes at least 64 bytes, so one for every 64 bytes of the region is more than it holds.
task<void> chain(exec::executor& ex, int depth) {
  if (depth == 0) {
    co_await ex.sleep_for(time::milliseconds(10));
    co_return;
  }
  co_await chain(ex, depth - 1);
}
#endif

task<void> app(exec::executor& ex, exec::interrupt_source& irq) {
#ifdef VTR_DEMO_FRAMES
  // Before the scope: an exception may not leave a scope with children still running.
  const auto depth = static_cast<int>(platform::frame_pool_bytes() / 64);
  platform::print("awaiting a chain of %d frames\n", depth);
  co_await chain(ex, depth);
  platform::print("the chain completed: the pools were not exhausted\n");
#endif
  exec::task_scope s(ex);
  s.spawn(irq_waiter(irq, 10));
  s.spawn(irq_raiser(ex, 10));
  s.spawn(ticker(ex, "fast", time::milliseconds(100), 5));
  s.spawn(ticker(ex, "slow", time::milliseconds(250), 2));
  co_await s.join();
}

#ifdef VTR_DEMO_OVERFLOW
// Unbounded on purpose: it must end in the stack-limit fault. The volatile bound keeps
// the compiler from proving the recursion infinite.
volatile int depth_limit = 1 << 30;
[[gnu::noinline]] int recurse(int depth) {
  volatile char pad[256];
  pad[0] = static_cast<char>(depth);
  if (depth >= depth_limit)
    return 0;
  return recurse(depth + 1) + pad[0];
}
#endif
} // namespace

int vtr::platform::app_main() noexcept {
  platform::print("riscv32-virt: RV32 (Hazard3 ISA), timer %u Hz, %u interrupt lines, system "
                  "pages %u bytes\n",
                  static_cast<unsigned>(platform::timer_hz()), platform::interrupt_lines{}.lines(),
                  static_cast<unsigned>(platform::frame_pool_bytes()));
#ifdef VTR_DEMO_OVERFLOW
  platform::print("recursing\n");
  return recurse(0);
#endif
#ifdef VTR_DEMO_GUARD_TOP
  // The guard's last word, just below the stack: the whole reserved region is protected
  // (review RV-4).
  platform::print("storing below the stack\n");
  *reinterpret_cast<volatile std::uint32_t*>(reinterpret_cast<std::uintptr_t>(__stack_bottom) - 4) =
      0;
  platform::print("the guard did not fault\n");
  return 0;
#endif
#ifdef VTR_DEMO_GUARD_LOAD
  // A load from the guard's first word is an overflow too (review RV-6).
  platform::print("loading from the guard\n");
  const std::uint32_t v = *reinterpret_cast<volatile std::uint32_t*>(__stack_guard);
  platform::print("the guard did not fault (%u)\n", static_cast<unsigned>(v));
  return 0;
#endif
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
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
  const auto f = platform::default_frames();
  const auto irqs = platform::interrupts_taken();
  platform::print("done in %lld ms: %d ticks, %u timer and %u device interrupts, %u idle "
                  "waits\n",
                  static_cast<long long>(elapsed.ns / 1'000'000), ticks_seen,
                  static_cast<unsigned>(irqs.timer), static_cast<unsigned>(irqs.device),
                  static_cast<unsigned>(ex.stats().idle_waits));
  platform::print("frames: %u allocated, %u in use, largest %u bytes, %u not in a class\n",
                  static_cast<unsigned>(f.allocations), static_cast<unsigned>(f.in_use),
                  static_cast<unsigned>(f.largest), static_cast<unsigned>(f.fallbacks));
  // TCG runs the guest slower than real time between timer interrupts: a loose upper bound.
  // The loop must have slept on the timer, not polled the clock: about one idle wait per
  // sleep (17 on QEMU), each ended by the deadline's interrupt or a line's.
  const auto waits = ex.stats().idle_waits;
  const bool slept = irqs.timer >= 7 && waits >= 7 && waits <= 64;
  const bool pages_ok = pages_are_free_ram();
  const bool ok = idle_took < time::milliseconds(100) && irq_got == 10 && ticks_seen == 7 &&
                  f.in_use == 0 && irqs.device == 10 && elapsed >= time::milliseconds(500) &&
                  elapsed < time::milliseconds(3000) && slept && pages_ok;
  platform::print("constrained demo %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}
