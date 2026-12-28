// The lights of pico2_crossing.hpp on a simulated Pico 2, looked at in the middle of each second.
#include "pico2_crossing.hpp"

#include <cstdio>
#include <vtr/pico2/testing/sim_pico.hpp>

namespace pico = vtr::pico2;

int main() {
  pico::testing::sim_pico board;
  pico::basic_computer computer(board.chip(), crossing::wires);
  (void)computer.start();
  for (int second = 0; second < 12; ++second)
    board.at(vtr::time::milliseconds(1000 * second + 500), [&board, second] {
      const auto& lit = board.pins.level;
      std::printf("%2d s:%s%s%s\n", second, lit[18] ? " red" : "", lit[17] ? " yellow" : "",
                  lit[16] ? " green" : "");
    });
  computer.run(crossing::run(computer, 2));
  std::printf("%u faults\n", board.faults());
}
