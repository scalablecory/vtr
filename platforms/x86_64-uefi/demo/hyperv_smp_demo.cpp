// Several virtual processors on Hyper-V's interface (hal/hyperv): one reference clock for
// all, and on each core a SynIC, a synthetic timer and an executor that sleeps on it while
// the other cores ring its doorbell line. With the x2APIC and the TSC-deadline timer
// hidden, the cores also start, and ring each other, through the memory-mapped APIC.
#include <atomic>
#include <cstdint>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;
using platform::print;

constexpr unsigned core_count = 4, bell_line = 6;
constexpr int rounds = 20;

hyperv::page reference_page, message_pages[core_count], event_pages[core_count];
hyperv::reference_clock* shared_clock = nullptr;
std::atomic<unsigned> ready{0}, finished{0};

struct core_result {
  int sleeps = 0;
  std::uint32_t vp = ~0u;
  std::atomic<int> bells{0}; // taken by this core; the core that rings reads it
  std::uint64_t timer_interrupts = 0;
};
core_result results[core_count];

// Sleeps, and after each sleep rings the next core, then waits until it has taken the bell:
// two on the way at once would count as one. A lost bell ends the wait after a second.
task<void> ring(exec::executor& ex, unsigned core) {
  const unsigned next = (core + 1) % core_count;
  for (int i = 0; i < rounds; ++i) {
    const time::instant until = ex.now() + time::milliseconds(5);
    co_await ex.sleep_for(time::milliseconds(5));
    if (ex.now() >= until)
      ++results[core].sleeps;
    (void)platform::interrupt_core(next, bell_line);
    for (int wait = 0; wait < 1000 && results[next].bells.load(std::memory_order_acquire) <= i;
         ++wait)
      co_await ex.sleep_for(time::milliseconds(1));
  }
}
task<void> answer(exec::interrupt_source& irq, unsigned core) {
  for (int i = 0; i < rounds; ++i)
    if (co_await irq.wait(bell_line))
      results[core].bells.fetch_add(1, std::memory_order_release);
}
task<void> work(exec::executor& ex, exec::interrupt_source& irq, unsigned core) {
  exec::task_scope both(ex);
  both.spawn(ring(ex, core));
  both.spawn(answer(irq, core));
  co_await both.join();
}

void run_core(unsigned core) noexcept {
  const hyperv::features offered = hyperv::require_hyperv();
  hyperv::synic synic(offered, message_pages[core], event_pages[core]);
  hyperv::idle_source idle(offered, *shared_clock, synic);
  exec::executor ex{time::clock_ref(*shared_clock)};
  exec::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  results[core].vp = hyperv::vp_index(offered);
  ready.fetch_add(1, std::memory_order_acq_rel);
  while (ready.load(std::memory_order_acquire) < core_count)
    platform::cpu::pause();
  exec::run(ex, work(ex, irq, core), idle, irq);
  results[core].timer_interrupts = platform::interrupts_taken().timer;
  platform::set_interrupt_sink(nullptr);
  finished.fetch_add(1, std::memory_order_acq_rel);
}
} // namespace

int vtr::platform::app_main() noexcept {
  const hyperv::features offered = hyperv::require_hyperv();
  hyperv::reference_clock clock(offered, reference_page);
  shared_clock = &clock;
  const unsigned running = platform::start_cores(core_count, &run_core);
  print("hyperv smp: %u of %u cores started\n", running, core_count);
  if (running != core_count)
    return 1;
  run_core(0);
  while (finished.load(std::memory_order_acquire) < core_count)
    platform::cpu::pause();
  bool ok = true;
  for (unsigned core = 0; core < core_count; ++core) {
    const auto& r = results[core];
    print("hyperv smp: core %u is vp %u, %d of %d sleeps, %d of %d bells\n", core, r.vp, r.sleeps,
          rounds, r.bells.load(), rounds);
    ok = ok && r.sleeps == rounds && r.bells.load() == rounds && r.vp == core &&
         r.timer_interrupts >= static_cast<std::uint64_t>(rounds);
  }
  print(ok ? "hyperv smp ok\n" : "hyperv smp FAILED\n");
  return ok ? 0 : 1;
}
