// The lamp's program for a Pico 2, its list and its tasks as the image has them
// (examples/ti_lamp_pico2.hpp), on the simulated board.
#include "../examples/ti_lamp_pico2.hpp"

#include <cstdlib>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>

namespace pico = vtr::pico2;
using pico::testing::sim_pico;
using vtr::time::milliseconds;

TEST_CASE("lamp on a pico 2: warm, the button, and a thermometer that comes off and is back") {
  using ext = vtr::rp2350::testing::gpio_model::ext;
  sim_pico board;
  vtr::ti::testing::tmp117_model part(board.chips_time);
  board.connect(2, 3, 0x48, part);
  part.celsius = 25;
  pico::basic_computer computer(board.chip(), heat_lamp::wires);
  std::string lit; // the lamp once a second, from 1.5 s on
  for (int n = 1; n <= 12; ++n)
    board.at(milliseconds(1000 * n + 500), [&] { lit += board.pins.level[17] ? '#' : '.'; });
  const auto press = [&](int from, int until) {
    board.at(milliseconds(from), [&] { board.pins.drive(4, ext::low); });
    board.at(milliseconds(until), [&] { board.pins.drive(4, ext::high); });
  };
  bool at_first = false;
  board.at(milliseconds(100), [&] { at_first = board.pins.level[17]; });
  board.at(milliseconds(2600), [&] { part.celsius = 30.5; });
  press(4600, 4700); // the limit is 31
  press(6600, 7600); // held: it is 30 again
  board.at(milliseconds(8600), [&] { part.celsius = 25; });
  board.at(milliseconds(9600), [&] { part.nak = true; }); // it comes off, for a second
  board.at(milliseconds(10'600), [&] { part.nak = false; });
  vtr::io::cancel_source stop;
  board.at(milliseconds(12'800), [&] { stop.request_cancel(); });
  heat_lamp::run(computer, stop.token());
  computer.clock().wait_us(5000); // the last words are still on the wire

  CHECK(at_first); // nothing is known yet
  CHECK_EQ(lit, std::string("..##...#.#.."));
  CHECK(board.pins.level[17]); // nobody watches any more
  CHECK_EQ(board.heard(0), std::string("the device has nothing to read yet\r\n"
                                       "nobody answers at this address: check the wiring and "
                                       "the address pins\r\n"
                                       "canceled\r\n"));
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("lamp on a pico 2: when its time stands still the watchdog ends it") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static sim_pico board;
        static vtr::ti::testing::tmp117_model part(board.chips_time);
        board.connect(2, 3, 0x48, part);
        part.celsius = 25;
        pico::basic_computer computer(board.chip(), heat_lamp::wires);
        board.at(milliseconds(20'500), [] { // for 20 seconds all was well
          if (board.dog.ended || board.pins.level[17] || board.pins.transitions(17) < 38)
            std::_Exit(1); // it was dark, and blinked once a second
          board.ticks.timer0.dead = true;
        });
        // Nothing wakes the program any more. The chip would start anew, and the lamp be lit.
        board.at(milliseconds(29'000), [] { std::_Exit(board.dog.ended ? 0 : 2); });
        heat_lamp::run(computer);
        return false;
      },
      20));
}

// A thermometer whose third answer never comes.
struct hung_sensor {
  vtr::exec::executor& time;
  int left = 2;
  vtr::task<vtr::serial_bus::result<vtr::ti::tmp117::temperature>> latest(vtr::ti::tmp117::config) {
    if (left-- == 0)
      co_await time.sleep_for(vtr::time::seconds(1'000'000));
    co_return std::unexpected(vtr::serial_bus::device_error::empty);
  }
};

TEST_CASE("lamp on a pico 2: a hung watch is noticed although the button's task goes on") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static sim_pico board;
        static unsigned slept = 0; // how often the program slept before the press
        pico::basic_computer computer(board.chip(), heat_lamp::wires);
        auto [lamp, button, bus, text, dog] = computer.start();
        hung_sensor sensor{computer.time()};
        using ext = vtr::rp2350::testing::gpio_model::ext;
        // The last round began at 2 s.
        board.at(milliseconds(5000), [] {
          slept = board.sleeps;
          board.pins.drive(4, ext::low);
        });
        board.at(milliseconds(5100), [] { board.pins.drive(4, ext::high); });
        board.at(milliseconds(9800), [] {
          if (board.dog.ended || board.sleeps < slept + 3 || // the press was seen, and its end
              !board.pins.level[17])                         // it hangs with the lamp lit
            std::_Exit(1);
        });
        board.at(milliseconds(10'200), [] { std::_Exit(board.dog.ended ? 0 : 2); });
        computer.run(guard(computer.time(), sensor, button, lamp, dog, pico::say));
        return false;
      },
      20));
}

TEST_CASE("lamp on a pico 2: it is lit when the clocks do not start") {
  sim_pico board;
  board.clocks.xin_hz = 0;
  pico::basic_computer computer(board.chip(), heat_lamp::wires);
  bool threw = false;
  try {
    heat_lamp::run(computer);
  } catch (const vtr::io_failure& e) {
    threw = e.is(pico::start_error::crystal);
  }
  CHECK(threw);
  CHECK(board.pins.level[17]);
}
