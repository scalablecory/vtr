// A device that holds its interrupt until its driver has served it, on a line of the run loop: the
// board's CMSDK dual timer, which keeps line 0 up until INTCLR is written. The driver is a
// coroutine, so the handler has to shut the line, or it would run again and again and the coroutine
// never.
//
// - While the timer holds the line, unserved, other tasks run and one interrupt was taken.
// - Each wait opens the line (decision 0237). The one after the timer was served, 20 ms late,
//   brings the one interrupt that the NVIC had pended when the handler returned, with nothing
//   to serve, and the one after that the timer's next.
// - Pulses on a line that is shut (line 1, by the NVIC's software trigger, not through
//   self_interrupt, which opens the line) wait for the next wait, and come as one.
// - self_interrupt reaches a line that nobody opened again.
//
// A wait that nothing ends would hang the image: a guard ends it after 5 s with "FAILED".
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;

volatile std::uint32_t& mmio(std::uintptr_t address) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(address);
}

struct dual_timer {
  static constexpr std::uintptr_t load = 0x5000'2000, control = load + 0x08, clear = load + 0x0c,
                                  raw_status = load + 0x10;
  static void start(std::uint32_t ticks) noexcept {
    mmio(load) = ticks;
    mmio(control) = 0xe2; // enabled, periodic, interrupt, 32 bits
  }
  static void stop() noexcept { mmio(control) = 0; }
  static bool holds() noexcept { return (mmio(raw_status) & 1u) != 0; }
  static void serve() noexcept { mmio(clear) = 1; }
};

constexpr unsigned timer_line = 0, pulse_line = 1, first_line_irq = 5;
void pulse() noexcept { mmio(0xe000'ef00) = first_line_irq + pulse_line; } // NVIC STIR

unsigned taken() noexcept { return static_cast<unsigned>(platform::interrupts_taken().device); }

bool passed = true;
void check(const char* what, bool right) noexcept {
  platform::print("held line: %s: %s, %u taken\n", what, right ? "ok" : "FAILED", taken());
  passed &= right;
}

task<void> guard(exec::executor& ex) {
  co_await ex.sleep_for(time::seconds(5));
  platform::print("held line: FAILED: an interrupt never came\n");
  platform::finish(1);
}

task<void> driver(exec::executor& ex, platform::interrupt_source& irq) {
  dual_timer::start(2'000'000); // 100 ms at 20 MHz
  (void)co_await irq.wait(timer_line);
  co_await ex.sleep_for(time::milliseconds(20));
  check("held and not served, others run", dual_timer::holds() && taken() == 1);

  dual_timer::serve();
  (void)co_await irq.wait(timer_line);
  check("one more, with nothing to serve", !dual_timer::holds() && taken() == 2);
  (void)co_await irq.wait(timer_line);
  check("the next one", dual_timer::holds() && taken() == 3);
  dual_timer::stop();
  dual_timer::serve();

  pulse();
  co_await ex.sleep_for(time::milliseconds(5)); // polled: the wait finds it, and opens nothing
  (void)co_await irq.wait(pulse_line);
  check("a pulse", taken() == 4);
  pulse();
  pulse();
  co_await ex.sleep_for(time::milliseconds(5));
  check("two pulses on a shut line wait", taken() == 4);
  (void)co_await irq.wait(pulse_line);
  co_await ex.sleep_for(time::milliseconds(5));
  check("and come as one", taken() == 5);

  platform::self_interrupt(pulse_line);
  co_await ex.sleep_for(time::milliseconds(5)); // no wait, which would open the line too
  check("self_interrupt on a shut line", taken() == 6);
}
} // namespace

int vtr::platform::app_main() noexcept {
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  platform::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  platform::idle_source idle;
  start_detached(guard(ex));
  exec::run(ex, driver(ex, irq), idle, irq);
  platform::set_interrupt_sink(nullptr);
  platform::print("held line demo %s\n", passed ? "ok" : "FAILED");
  platform::finish(passed ? 0 : 1);
}
