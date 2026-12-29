// The program of pico2_answers.hpp on a simulated Pico 2, with a simulated computer at its cable:
// somebody types into a terminal, and later a script asks for the temperature.
#include "pico2_answers.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/pico2/testing/sim_usb.hpp>

namespace pico = vtr::pico2;
using vtr::time::milliseconds;

// What a terminal shows of it: the board's question at each opening has no picture.
void show(const std::string& got) {
  for (const char one : got)
    if (one != '\r' && one != '\x01' && one != '\x02')
      std::putchar(one);
}

// guide: person
vtr::task<void> person(pico::testing::sim_pico& board, pico::testing::sim_computer& pc) {
  co_await pc.wait(milliseconds(100)); // the plug is in
  const bool met = co_await pc.meet();
  const bool opened = co_await pc.open();
  if (!met || !opened)
    std::puts("No serial port came.");
  std::string seen = co_await pc.read(milliseconds(500));
  for (const char* const line : {"hello\r", "lamp on\r", "temperature\r"}) {
    if (!co_await pc.type(line, 1)) // key by key
      std::puts("The board took no key.");
    seen += co_await pc.read(milliseconds(200));
  }
  show(seen);
  std::printf("(The lamp is %s.)\n", board.pins.level[pico::led_pin] ? "lit" : "dark");
}
// guide: end

// printf 'temperature\n' >&3, and then head -n 2 <&3
vtr::task<void> script(pico::testing::sim_computer& pc) {
  const bool closed = co_await pc.close();
  co_await pc.wait(milliseconds(1000));
  const bool opened = co_await pc.open();
  const bool sent = co_await pc.type("temperature\n");
  if (!closed || !opened || !sent)
    std::puts("The script got no port.");
  std::puts("--- the script");
  show(co_await pc.read(milliseconds(300)));
}

vtr::task<void> both(pico::testing::sim_pico& board, pico::testing::sim_computer& pc) {
  co_await person(board, pc);
  board.adc.warm(41.5);
  co_await script(pc);
  std::printf("%u faults\n", board.faults());
  std::_Exit(std::fflush(stdout) == 0 ? 0 : 1); // the board's program has no end of its own
}

int main() {
  static pico::testing::sim_pico board;
  board.adc.warm(27.3); // the chip's temperature
  static pico::testing::sim_computer pc(board.usb);
  pc.begin(both(board, pc));
  static pico::basic_computer computer(board.chip(), answers::wires);
  answers::run(computer);
}
