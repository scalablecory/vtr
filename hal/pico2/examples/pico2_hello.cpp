// The program of pico2_hello.hpp on a simulated Pico 2, with a simulated computer at its cable.
// Somebody opens a terminal there two and a half seconds after they plugged the board in.
#include "pico2_hello.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/pico2/testing/sim_usb.hpp>

namespace pico = vtr::pico2;
using vtr::time::milliseconds;

// guide: computer
vtr::task<void> somebody(pico::testing::sim_pico& board, pico::testing::sim_computer& pc) {
  co_await pc.wait(milliseconds(100)); // the plug is in
  const bool met = co_await pc.meet(); // the computer asks what it is
  co_await pc.wait(milliseconds(2500));
  const bool opened = co_await pc.open();
  if (!met || !opened)
    std::puts("No serial port came.");
  const std::string seen = co_await pc.read(milliseconds(3000));
  std::printf("%s%u faults\n", seen.c_str(), board.faults());
  std::_Exit(std::fflush(stdout) == 0 ? 0 : 1); // the board's program has no end of its own
}

int main() {
  static pico::testing::sim_pico board;
  static pico::testing::sim_computer pc(board.usb);
  pc.begin(somebody(board, pc));
  static pico::basic_computer computer(board.chip(), hello::wires);
  hello::run(computer);
}
// guide: end
