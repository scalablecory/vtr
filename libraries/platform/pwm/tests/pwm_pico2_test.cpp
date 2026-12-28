// The fan's program for a Pico 2, its list and its task as the image has them
// (examples/pwm_pico2.hpp), on the simulated board. The fan gets what the pin does turned round.
#include "../examples/pwm_pico2.hpp"

#include <cstdlib>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>
#include <vtr/time/time.hpp>

namespace pico = vtr::pico2;
using pico::testing::sim_pico;
using vtr::time::milliseconds;

// How fast the fan is told to turn at `ms`, in percent.
static void look(sim_pico& board, int ms, int& percent) {
  board.at(milliseconds(ms),
           [&] { percent = static_cast<int>(100 * (1 - board.high_share(16)) + 0.5); });
}
static bool near(int percent, int wanted) { return percent >= wanted - 1 && percent <= wanted + 1; }

TEST_CASE("cooler on a pico 2: the fan follows the box, and turns fast while nobody knows") {
  sim_pico board;
  vtr::ti::testing::tmp117_model part(board.chips_time);
  board.connect(2, 3, 0x48, part);
  part.celsius = 25;
  pico::basic_computer computer(board.chip(), cooler::wires);
  int unknown = 0, cool = 0, warm = 0, hot = 0, off = 0, back = 0;
  look(board, 500, unknown); // the first look has set the thermometer up
  look(board, 2500, cool);
  board.at(milliseconds(2700), [&] { part.celsius = 38; });
  look(board, 4500, warm);
  board.at(milliseconds(4700), [&] { part.celsius = 60; });
  look(board, 6500, hot);
  board.at(milliseconds(6700), [&] { part.celsius = 25; });
  board.at(milliseconds(8700), [&] { part.nak = true; }); // it comes off, for a second
  look(board, 9500, off);
  board.at(milliseconds(9700), [&] { part.nak = false; });
  look(board, 12'500, back);
  vtr::io::cancel_source stop;
  board.at(milliseconds(12'800), [&] { stop.request_cancel(); });
  cooler::run(computer, stop.token());
  computer.clock().wait_us(5000); // the last words are still on the wire

  CHECK_EQ(board.high_share(16), 0.0); // it was stopped: full speed, while the computer is there
  CHECK_EQ(unknown, 100);
  CHECK(near(cool, 30));
  CHECK(near(warm, 58));
  CHECK_EQ(hot, 100);
  CHECK_EQ(off, 100);
  CHECK(near(back, 30));
  CHECK_EQ(board.heard(0), std::string("the device has nothing to read yet\r\n"
                                       "nobody answers at this address: check the wiring and "
                                       "the address pins\r\n"));
  CHECK_EQ(board.faults(), 0u);
}

// The fan goes on at 30 percent by itself, in a box that may get warm.
TEST_CASE("cooler on a pico 2: a program that hangs is started anew") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static sim_pico board;
        static vtr::ti::testing::tmp117_model part(board.chips_time);
        static int fan = 0;
        board.connect(2, 3, 0x48, part);
        part.celsius = 25;
        pico::basic_computer computer(board.chip(), cooler::wires);
        // The last round begins at about 5 s, and nothing wakes the program after it.
        board.at(milliseconds(5500), [] { board.ticks.timer0.dead = true; });
        look(board, 8500, fan);
        board.at(milliseconds(12'500), [] {
          if (board.dog.ended || !near(fan, 30))
            std::_Exit(1);
        });
        board.at(milliseconds(13'500), [] { std::_Exit(board.dog.ended ? 0 : 2); });
        cooler::run(computer);
        return false;
      },
      20));
}

namespace {
// The board's fan, whose timer takes no speed while `refuses`.
template <class Fan>
struct stubborn {
  Fan* fan;
  const bool* refuses;
  [[nodiscard]] vtr::pwm::result<vtr::pwm::waveform>
  quantize(const vtr::pwm::waveform& wave) const noexcept {
    return fan->quantize(wave);
  }
  [[nodiscard]] auto apply(const vtr::pwm::waveform& wave,
                           vtr::io::cancel_token stop = {}) noexcept {
    return fan->apply(*refuses ? vtr::pwm::waveform{.period_ns = 0, .enabled = true} : wave, stop);
  }
  [[nodiscard]] vtr::pwm::waveform current() const noexcept { return fan->current(); }
};

// Runs the task with a fan that takes no speed from 5.5 s to `until`, and never returns: the
// process exits with 0 when the watchdog started the board anew in the second before `wanted`, or
// did not by 25 s for a `wanted` of 0.
bool restarts(int until, int wanted) {
  static sim_pico board;
  static vtr::ti::testing::tmp117_model part(board.chips_time);
  static bool refuses = false;
  board.connect(2, 3, 0x48, part);
  pico::basic_computer computer(board.chip(), cooler::wires);
  board.at(milliseconds(5500), [] { refuses = true; });
  board.at(milliseconds(until), [] { refuses = false; });
  for (int second = 6; second <= 25; ++second)
    board.at(milliseconds(1000 * second), [second, wanted] {
      if (board.dog.ended || second == 25)
        std::_Exit((board.dog.ended ? second : 0) == wanted ? 0 : 1);
    });
  auto [fan, bus, text, dog] = computer.start();
  vtr::ti::tmp117::thermometer thermometer(bus.chip(0x48), computer.time());
  stubborn wrapped{&fan, &refuses};
  // It says nothing: the simulated wire takes most of the test's time.
  computer.run(cool(computer.time(), thermometer, wrapped, dog, [](const char*) {}));
  return false;
}
} // namespace

// It would turn at the last speed for ever, while the box gets warm. The round that began at about
// 6 s was the last one after a speed that was set.
TEST_CASE("cooler on a pico 2: a fan that takes no speed for eight seconds restarts the board") {
  CHECK(vtr::testing::holds_in_child([] { return restarts(24'000, 15); }, 20));
}
TEST_CASE("cooler on a pico 2: a fan that takes its speed again in time restarts nothing") {
  CHECK(vtr::testing::holds_in_child([] { return restarts(12'000, 0); }, 20));
}

TEST_CASE("cooler on a pico 2: the fan turns fast when the clocks do not start") {
  sim_pico board;
  board.clocks.xin_hz = 0;
  pico::basic_computer computer(board.chip(), cooler::wires);
  bool threw = false;
  try {
    cooler::run(computer);
  } catch (const vtr::io_failure& e) {
    threw = e.is(pico::start_error::crystal);
  }
  CHECK(threw);
  CHECK(!board.pins.level[16]);
}
