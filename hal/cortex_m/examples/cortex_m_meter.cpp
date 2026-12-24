// A water meter that raises an interrupt for each litre, and holds it until the program has told
// the meter that it was seen. Most devices do.
#include <cstdint>
#include <vtr/coro/task.hpp>
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/time/time.hpp>

namespace cm = vtr::cortex_m;

constexpr unsigned meter_line = 0;

// The bench: a timer of the board, on line 0, stands for the meter, with a litre each half second.
namespace meter {
volatile std::uint32_t& at(std::uintptr_t offset) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(0x5000'2000 + offset);
}
void start() noexcept {
  at(0x00) = 10'000'000; // at 20 MHz
  at(0x08) = 0xe2;       // on, for ever, 32 bits, with its interrupt
}
void stop() noexcept { at(0x08) = 0; }
bool has_litre() noexcept { return at(0x10) != 0; }
void seen() noexcept { at(0x0c) = 1; } // now the meter lets go
} // namespace meter

vtr::task<void> count(vtr::exec::interrupt_source& interrupts) {
  for (int litres = 0; litres < 3;) {
    co_await interrupts.wait(meter_line);
    if (meter::has_litre()) { // ask: an interrupt may come with nothing behind it
      cm::print("meter: %d\n", ++litres);
      meter::seen();
    }
    cm::enable_line(meter_line); // the handler shut it
  }
  meter::stop();
}

void read_meter() {
  cm::timer_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::exec::interrupt_source interrupts(executor);
  cm::set_interrupt_sink(&interrupts);
  meter::start();
  cm::idle_source idle;
  vtr::exec::run(executor, count(interrupts), idle, interrupts);
  cm::set_interrupt_sink(nullptr); // `interrupts` ends here
}
