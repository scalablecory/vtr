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

#ifdef VTR_SMP_CONSOLE
// Every core prints lines at once: each must reach the console whole (the test forbids a
// broken one). Lines are <core:number:the core's digit 32 times>.
std::atomic<unsigned> console_done{0};
void console_work(unsigned core) noexcept {
  char digits[33]; // one digit, the core's last, repeated: not a number's text
  for (int i = 0; i < 32; ++i)
    digits[i] = static_cast<char>('0' + core % 10);
  digits[32] = 0;
  ready.fetch_add(1, std::memory_order_acq_rel);
  while (ready.load(std::memory_order_acquire) < expected_cores)
    platform::cpu::pause();
  for (unsigned line = 0; line < 100; ++line)
    platform::print("<%u:%03u:%s>\n", core, line, digits);
  console_done.fetch_add(1, std::memory_order_acq_rel);
}
#endif

#ifdef VTR_SMP_OVERFLOW
[[gnu::noinline]] int recurse(volatile int* p, int n) {
  volatile int pad[256];
  pad[0] = n;
  return n == 0 ? *p : recurse(pad, n - 1) + pad[0];
}
#endif

#ifdef VTR_SMP_DOORBELL
// The cross-core doorbell (M3 review M3A-6): cores 0 and 1 pass a counter back and forth
// `rounds` times through two rings, each sleeping in its idle wait between messages with no
// timer armed, so only the other core's interrupt_core wakes it. The sleeper's wake_flag
// says when to ring; a lost wakeup leaves both asleep for ever (the test's timeout).
} // namespace
#include <vtr/sync/rings.hpp>
namespace {
constexpr int rounds = 2000;
constexpr unsigned bell_line = 6;
sync::spsc_ring<std::uint32_t, 16> inbox[2];
sync::wake_flag<> sleeping[2];
std::atomic<unsigned> rings_sent{0};
int bad_values = 0, received[2] = {};

task<void> take(exec::interrupt_source& irq, unsigned me, std::uint32_t* v) {
  for (;;) {
    if (inbox[me].drain([&](std::uint32_t x) noexcept { *v = x; }, 1) == 1)
      co_return;
    sleeping[me].prepare_sleep();
    if (inbox[me].empty())
      (void)co_await irq.wait(bell_line);
    sleeping[me].awake();
  }
}
void give(unsigned to, std::uint32_t v) {
  while (!inbox[to].try_push(v))
    platform::cpu::pause(); // at most one message in flight each way: never full
  if (sleeping[to].should_ring()) {
    rings_sent.fetch_add(1, std::memory_order_relaxed);
    if (!platform::interrupt_core(to, bell_line))
      ++bad_values;
  }
}
task<void> pingpong(exec::interrupt_source& irq, unsigned me) {
  const unsigned peer = 1 - me;
  if (me == 0)
    give(peer, 0);
  for (int i = 0; i < rounds; ++i) {
    std::uint32_t v = 0;
    co_await take(irq, me, &v);
    if (v != static_cast<std::uint32_t>(2 * i + (me == 0 ? 1 : 0)))
      ++bad_values;
    ++received[me];
    if (me == 1 || i + 1 < rounds)
      give(peer, v + 1);
  }
}
void doorbell_work(unsigned core) noexcept {
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  platform::idle_source idle;
  ready.fetch_add(1, std::memory_order_acq_rel);
  while (ready.load(std::memory_order_acquire) < 2)
    platform::cpu::pause();
  exec::run(ex, pingpong(irq, core), idle, irq);
  results[core].elapsed_ms = 0;
  results[core].device_irqs = platform::interrupts_taken().device;
  results[core].timer_irqs = ex.stats().idle_waits;
  platform::set_interrupt_sink(nullptr);
  finished.fetch_add(1, std::memory_order_acq_rel);
}
#endif

#ifdef VTR_SMP_SHORT
// Too few system pages for every core's frames (CA-5): start_cores starts the cores it
// could prepare and reports the first it could not, instead of a core panicking at its
// first frame. Each started core takes and frees a frame-sized block.
// The system pages grow from memory() (decision 0113), so the demo leaves them none:
// it takes every chunk memory() has and fills the heap's current chunk, then gives back
// the last chunk it took, which holds the cores' stacks (start_cores' one allocation from
// memory(), under a chunk for up to six more cores) and nothing for their frames.
void exhaust_memory() noexcept {
  auto& m = platform::memory();
  std::span<std::byte> last;
  while (auto chunk = m.allocate(m.chunk_size(), m.chunk_size()))
    last = *chunk;
  while (alloc::untracked_pages::allocate(alloc::page_bytes)) {
  }
  if (!last.empty())
    m.deallocate(last, m.chunk_size());
}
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
  exec::executor ex{time::clock_ref(clock)};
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
  exhaust_memory();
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
#ifdef VTR_SMP_CONSOLE
  expected_cores = want;
  const unsigned on = platform::start_cores(want, &console_work);
  if (on != want)
    return 1;
  console_work(0);
  const auto console_until = platform::clock{}.now() + time::seconds(10);
  while (console_done.load(std::memory_order_acquire) < on &&
         platform::clock{}.now() < console_until)
    platform::cpu::pause();
  const bool console_ok = console_done.load(std::memory_order_acquire) == on;
  platform::print("smp console: %u cores printed\n", on);
  platform::print(console_ok ? "smp console ok\n" : "smp console FAILED\n");
  return console_ok ? 0 : 1;
#endif
#ifdef VTR_SMP_DOORBELL
  // Core 1 waits for core 0's ready, which follows start_cores' return: interrupt_core
  // reaches core 0 from then on.
  const unsigned two = platform::start_cores(2, &doorbell_work);
  platform::print("smp doorbell: %u cores\n", two);
  if (two != 2)
    return 1;
  const auto t0 = platform::clock{}.now();
  doorbell_work(0);
  const auto until = platform::clock{}.now() + time::seconds(10);
  while (finished.load(std::memory_order_acquire) < 2 && platform::clock{}.now() < until)
    platform::cpu::pause();
  const auto ms = (platform::clock{}.now() - t0).ns / 1'000'000;
  const unsigned rang = rings_sent.load(std::memory_order_relaxed);
  platform::print("smp doorbell: %d and %d of %d messages, %u doorbells, %llu and %llu idle "
                  "waits, %lld ms, %d bad\n",
                  received[0], received[1], rounds, rang,
                  static_cast<unsigned long long>(results[0].timer_irqs),
                  static_cast<unsigned long long>(results[1].timer_irqs),
                  static_cast<long long>(ms), bad_values);
  // Each side slept at least sometimes (a doorbell woke it), and never more than once
  // per message.
  const bool bell_ok = finished.load(std::memory_order_acquire) == 2 && received[0] == rounds &&
                       received[1] == rounds && bad_values == 0 && rang > 0 && rang <= 2u * rounds;
  platform::print(bell_ok ? "smp doorbell ok\n" : "smp doorbell FAILED\n");
  return bell_ok ? 0 : 1;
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
