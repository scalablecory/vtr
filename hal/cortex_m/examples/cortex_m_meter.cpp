// A water meter that raises an interrupt for each litre, and keeps it raised until the program
// has told the meter that it was seen. Most devices do. The telling belongs into the handler.
#include <cstdint>
#include <vtr/coro/task.hpp>
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/cortex_m/interrupt_hook.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/time/time.hpp>

namespace cm = vtr::cortex_m;

constexpr unsigned meter_interrupt = 5; // the chip's number for it
constexpr unsigned meter_line = 4;      // the line that the coroutine waits for, 0 to 7

volatile std::uint32_t& at(std::uintptr_t address) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(address);
}

// The bench: a timer of the board stands for the meter, with a litre each half second.
namespace meter {
constexpr std::uintptr_t registers = 0x5000'2000;
void start() noexcept {
  at(registers + 0x00) = 10'000'000; // at 20 MHz
  at(registers + 0x08) = 0xe2;       // on, for ever, 32 bits, with its interrupt
}
void stop() noexcept { at(registers + 0x08) = 0; }
void seen() noexcept {
  at(registers + 0x0c) = 1; // "I have seen it": now the meter lets go
  // The answer to a question comes after the write has arrived.
  [[maybe_unused]] const std::uint32_t holds = at(registers + 0x10);
}
} // namespace meter

// Runs inside the handler. A coroutine cannot do this: while the meter holds its interrupt, the
// handler starts again as soon as it ends, and nothing else runs.
void litre_came() noexcept {
  meter::seen();
  cm::self_interrupt(meter_line); // wakes the coroutine, after the handler
}
VTR_CORTEX_M_INTERRUPT_HOOK(16 + meter_interrupt, &litre_came)

vtr::task<void> count(vtr::exec::interrupt_source& interrupts) {
  for (int litres = 1; litres <= 3; ++litres) {
    co_await interrupts.wait(meter_line);
    cm::print("meter: %d\n", litres);
  }
  meter::stop();
}

void read_meter() {
  cm::timer_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::exec::interrupt_source interrupts(executor);
  cm::set_interrupt_sink(&interrupts);

  // Lets the meter's interrupt through, at the lowest priority, as the others here are.
  *reinterpret_cast<volatile std::uint8_t*>(0xe000'e400 + meter_interrupt) = 0xff;
  at(0xe000'e100 + 4 * (meter_interrupt / 32)) = 1u << (meter_interrupt % 32);
  meter::start();

  cm::idle_source idle;
  vtr::exec::run(executor, count(interrupts), idle, interrupts);
  cm::set_interrupt_sink(nullptr); // `interrupts` ends here
}
