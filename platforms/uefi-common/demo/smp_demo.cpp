// Multicore start (decision 0037): every core the firmware describes runs its own executor
// with its own interrupt sink: timer sleeps (its TSC-deadline timer) and self-interrupt
// handoffs (its local APIC), at the same time as the others. The boot core checks what
// each did. With VTR_SMP_OVERFLOW, core 1 overflows its stack instead, which must end in
// the diagnosis, not a reset.
#include <atomic>
#include <vtr/allocators/pool.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;

constexpr int handoffs = 20;

struct core_result {
  unsigned index = ~0u;
  std::uint64_t id = 0; // the APIC id or MPIDR
  int handoffs = 0;
  std::uint64_t timer_irqs = 0, device_irqs = 0;
  std::int64_t elapsed_ms = 0;
};
core_result results[platform::max_cores];
std::atomic<unsigned> ready{0}, finished{0};
unsigned expected_cores = 1;

task<void> waiter(exec::interrupt_source& irq, int n, int* got) {
  for (int i = 0; i < n; ++i)
    if (co_await irq.wait(5))
      ++*got;
}
task<void> raiser(exec::executor& ex, int n) {
  for (int i = 0; i < n; ++i) {
    co_await ex.sleep_for(time::milliseconds(10));
    platform::self_interrupt(5);
  }
}
task<void> app(exec::executor& ex, exec::interrupt_source& irq, int* got) {
  exec::task_scope s(ex);
  s.spawn(waiter(irq, handoffs, got));
  s.spawn(raiser(ex, handoffs));
  co_await s.join();
}

#ifdef VTR_SMP_OVERFLOW
[[gnu::noinline]] int recurse(volatile int* p, int n) {
  volatile int pad[256];
  pad[0] = n;
  return n == 0 ? *p : recurse(pad, n - 1) + pad[0];
}
#endif

#ifdef VTR_SMP_SHORT
// Too few system pages for every core's frames (CA-5): start_cores starts the cores it
// could prepare and reports the first it could not, instead of a core panicking at its
// first frame. Each started core takes and frees a frame-sized block.
} // namespace
const std::size_t vtr::platform::heap_bytes = 1024 * 1024;
namespace {
std::atomic<unsigned> short_done{0};
void short_work(unsigned) noexcept {
  void* p = alloc::default_pool::allocate(200);
  if (p) {
    alloc::default_pool::deallocate(p, 200);
    short_done.fetch_add(1, std::memory_order_acq_rel);
  }
}
#endif

// The same work on every core.
void work(unsigned core) noexcept {
#ifdef VTR_SMP_OVERFLOW
  if (core == 1) {
    int x = 1;
    platform::print("core 1 overflows its stack\n");
    recurse(&x, 1 << 30);
  }
#endif
  platform::clock clock;
  exec::fixed_executor<8> ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  platform::idle_source idle;
  // Start together, so the cores' timers and interrupts overlap.
  ready.fetch_add(1, std::memory_order_acq_rel);
  while (ready.load(std::memory_order_acquire) < expected_cores)
    platform::cpu::pause();
  auto& r = results[core];
  const auto start = clock.now();
  exec::run(ex, app(ex, irq, &r.handoffs), idle, irq);
  r.elapsed_ms = (clock.now() - start).ns / 1'000'000;
  r.index = platform::this_core();
  r.id = platform::this_core_id();
  const auto irqs = platform::interrupts_taken();
  r.timer_irqs = irqs.timer;
  r.device_irqs = irqs.device;
  platform::set_interrupt_sink(nullptr);
  finished.fetch_add(1, std::memory_order_acq_rel);
}
} // namespace

int vtr::platform::app_main() noexcept {
  const unsigned want = platform::cores();
#ifdef VTR_SMP_SHORT
  short_work(0);
  const unsigned started = platform::start_cores(want, &short_work);
  const auto until = platform::clock{}.now() + time::seconds(10);
  while (short_done.load(std::memory_order_acquire) < started && platform::clock{}.now() < until)
    platform::cpu::pause();
  const unsigned done = short_done.load(std::memory_order_acquire);
  platform::print("smp short: %u of %u cores started, %u ran a frame\n", started, want, done);
  const bool short_ok = started < want && done == started;
  platform::print(short_ok ? "smp short ok\n" : "smp short FAILED\n");
  return short_ok ? 0 : 1;
#endif
  // Stored before any core starts: the started cores read it.
  expected_cores = want;
  const unsigned n = platform::start_cores(want, &work);
  platform::print("smp: %u of %u cores started\n", n, want);
  if (n != want)
    return 1;
  work(0);
  const auto deadline = platform::clock{}.now() + time::seconds(10);
  while (finished.load(std::memory_order_acquire) < n && platform::clock{}.now() < deadline)
    platform::cpu::pause();
  bool ok = finished.load(std::memory_order_acquire) == n;
  std::uint64_t ids_seen[platform::max_cores] = {};
  for (unsigned c = 0; c < n; ++c) {
    const auto& r = results[c];
    platform::print("core %u: id %llu, %d of %d handoffs, %llu timer and %llu device irqs, "
                    "%lld ms\n",
                    r.index, static_cast<unsigned long long>(r.id), r.handoffs, handoffs,
                    static_cast<unsigned long long>(r.timer_irqs),
                    static_cast<unsigned long long>(r.device_irqs),
                    static_cast<long long>(r.elapsed_ms));
    ok = ok && r.index == c && r.handoffs == handoffs &&
         r.device_irqs >= static_cast<std::uint64_t>(handoffs) && r.timer_irqs > 0 &&
         r.elapsed_ms >= 190 && r.elapsed_ms < 3000; // TCG runs AArch64 several times slower
    for (unsigned d = 0; d < c; ++d)
      ok = ok && ids_seen[d] != r.id; // each a different core
    ids_seen[c] = r.id;
  }
  platform::print(ok ? "smp demo ok\n" : "smp demo FAILED\n");
  return ok ? 0 : 1;
}
