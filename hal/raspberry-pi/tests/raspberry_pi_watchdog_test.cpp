// pi::watchdog on a simulated Pi: a loop that goes round, one that stands still, the times that it
// takes, a stop, and another board.
#include "bench.hpp"

#include <string_view>
#include <vtr/raspberry_pi/computer.hpp>
#include <vtr/raspberry_pi/watchdog.hpp>

using namespace pi_tests;
namespace pi = vtr::raspberry_pi;
using time::milliseconds;
using time::nanoseconds;
using time::seconds;

namespace {

using computer_type = sim_chip::computer_type;

struct box {
  sim::world world{};
  sim_chip chip{world};
  computer_type computer{chip};
  pi::watchdog<computer_type> dog{computer};

  ~box() {
    CHECK_EQ(chip.strange, 0u);
    CHECK_EQ(chip.power.bad_passwords, 0u);
  }
  // Time in which the program's loop does not come round.
  void stand_still(time::duration how_long) {
    const time::instant until = world.now() + how_long;
    while (world.now() < until)
      world.wait(until);
    (void)chip.poll();
  }
};

} // namespace

TEST_CASE("pi watchdog: the Pi starts again when the loop stands still, and not while it goes") {
  box one;
  one.computer.run([](box& on) -> task<void> {
    for (int round = 0; round < 30; ++round) {
      on.dog.start(seconds(10));
      CHECK_EQ(on.dog.left().ns, seconds(10).ns);
      co_await on.computer.time().sleep_for(seconds(2));
      CHECK_EQ(on.dog.left().ns, seconds(8).ns);
    }
    CHECK_EQ(on.chip.power.resets, 0u);
    on.stand_still(milliseconds(7'990));
    CHECK_EQ(on.chip.power.resets, 0u);
    on.stand_still(milliseconds(10));
    CHECK_EQ(on.chip.power.resets, 1u);
  }(one));
}

TEST_CASE("pi watchdog: one that was stopped bites no more") {
  box one;
  one.dog.start(seconds(1));
  one.dog.stop();
  CHECK_EQ(one.dog.left().ns, 0);
  one.stand_still(seconds(20));
  CHECK_EQ(one.chip.power.resets, 0u);
}

TEST_CASE("pi watchdog: a time that it cannot count is refused, and the one that runs goes on") {
  box one;
  one.dog.start(seconds(10));
  for (const time::duration never : {seconds(16), pi::watchdog_max + nanoseconds(1),
                                     time::duration::max(), seconds(0), seconds(-1)}) {
    bool refused = false;
    try {
      one.dog.start(never);
    } catch (const invalid_argument& e) {
      refused = e.is(pi::watchdog_error::time);
    }
    CHECK(refused);
    CHECK_EQ(one.dog.left().ns, seconds(10).ns);
  }
  one.dog.start(pi::watchdog_max);
  CHECK_EQ(one.dog.left().ns, pi::watchdog_max.ns);
}

TEST_CASE("pi watchdog: on another board nothing is touched") {
  box one;
  one.chip.firmware.revision = 0xc03111; // a Pi 4
  bool refused = false;
  try {
    one.dog.start(seconds(10));
  } catch (const invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
  CHECK_EQ(one.chip.power.wdog, 0u);
  CHECK_EQ(one.chip.power.rstc, 0u);
}

TEST_CASE("pi watchdog: its error has words") {
  CHECK_EQ(std::string_view(describe(pi::watchdog_error::time)),
           "the watchdog can wait for more than no time and less than 16 seconds");
  CHECK(to_errc(pi::watchdog_error::time) == errc::invalid_argument);
}
