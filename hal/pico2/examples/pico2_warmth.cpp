// A Raspberry Pi Pico 2 that tells how warm its chip is, and lights its lamp above 40 degrees: on a
// simulated board, whose chip somebody warms while a terminal is open.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vtr/charconv/floating.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/pico2/testing/sim_usb.hpp>
#include <vtr/time/time.hpp>

namespace pico = vtr::pico2;
using vtr::time::milliseconds;

// guide: warmth
constexpr pico::parts wires(pico::led, pico::temperature, pico::usb_text);

// Tells every second how warm the chip is. The lamp is lit above 40 degrees.
vtr::task<void> watch(auto& time, auto& lamp, auto& chip) {
  for (;;) {
    const auto degrees = co_await chip.read_celsius();
    if (degrees) {
      lamp.write(*degrees > 40);
      pico::say(vtr::charconv::fixed(*degrees, 0), " degrees Celsius");
    } else {
      pico::say(describe(degrees.error()));
    }
    co_await time.sleep_for(vtr::time::seconds(1));
  }
}
// guide: end

vtr::task<void> somebody(pico::testing::sim_pico& board, pico::testing::sim_computer& pc) {
  board.adc.warm(27.3);
  co_await pc.wait(milliseconds(100)); // the plug is in
  const bool met = co_await pc.meet();
  const bool opened = co_await pc.open();
  if (!met || !opened)
    std::puts("No serial port came.");
  std::string seen = co_await pc.read(milliseconds(1500));
  board.adc.warm(41.4);
  seen += co_await pc.read(milliseconds(1000));
  std::printf("%s(The lamp is %s.)\n%u faults\n", seen.c_str(),
              board.pins.level[pico::led_pin] ? "lit" : "dark", board.faults());
  std::_Exit(std::fflush(stdout) == 0 ? 0 : 1); // the board's program has no end of its own
}

int main() {
  static pico::testing::sim_pico board;
  static pico::testing::sim_computer pc(board.usb);
  pc.begin(somebody(board, pc));
  static pico::basic_computer computer(board.chip(), wires);
  auto [lamp, chip, text] = computer.start(); // in the order of the list
  computer.run(watch(computer.time(), lamp, chip));
}
