// The example programs, their lists and tasks as the images have them, on the simulated Pico 2.
#include "../examples/blink.hpp"

#include <cstdlib>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace pico = vtr::pico2;
using pico::testing::sim_pico;
using namespace vtr::time;

TEST_CASE("pico2 blink: the lamp goes on at once and changes every half second, for ever") {
  // The program has no end: it is stopped from outside, after a minute.
  CHECK(vtr::testing::holds_in_child([] {
    static sim_pico board;
    static unsigned changes = 0;
    board.at(milliseconds(250), [] {
      if (!board.pins.level[pico::led_pin])
        std::_Exit(2);
    });
    board.at(milliseconds(750), [] {
      if (board.pins.level[pico::led_pin])
        std::_Exit(3);
    });
    board.at(seconds(60), [] {
      changes = board.pins.transitions(pico::led_pin);
      std::_Exit(changes == 120 && board.faults() == 0 ? 0 : 4);
    });
    pico::basic_computer computer(board.chip(), blink::wires);
    auto [lamp] = computer.start();
    computer.run(blink::program(computer.time(), lamp));
    return false;
  }));
}
