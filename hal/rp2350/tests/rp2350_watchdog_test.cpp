// The watchdog (watchdog.hpp) over its register model: what it resets, its count, the call that
// begins it again, its end, and the times that it refuses.
#include <cstdint>
#include <vtr/regs/sim.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>
#include <vtr/rp2350/testing/watchdog_model.hpp>
#include <vtr/rp2350/timer.hpp>
#include <vtr/rp2350/watchdog.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace ticks_at = rp2350::ticks_regs;

namespace {

// The watchdog's own tick generator.
struct bench {
  using space = rp2350::testing::watchdog_model::sp;
  rp2350::testing::watchdog_model model;
  space ticks;
  rp2350::watchdog<space::bus_type> dog{model.registers.bus(), model.psm.bus(), ticks.bus()};

  explicit bench(bool ticking = true) {
    ticks.add(ticks_at::watchdog + ticks_at::ctrl, 4, regs::access::rw, 0,
              ticking ? &running : nullptr);
    ticks.add(ticks_at::watchdog + ticks_at::cycles, 4, regs::access::rw);
  }
  static std::uint64_t running(void*, space::slot& reg) noexcept {
    return (reg.value & ticks_at::ctrl_enable) != 0 ? reg.value | ticks_at::ctrl_running
                                                    : reg.value;
  }
  [[nodiscard]] unsigned faults() const {
    return model.registers.faults() + model.psm.faults() + ticks.faults() +
           model.registers.alias_reads;
  }
};

} // namespace

TEST_CASE("watchdog: its end starts the whole chip anew, but for the oscillators") {
  bench board;
  REQUIRE(board.dog.prepare(12));
  CHECK(board.model.resets_all());
  CHECK_EQ(board.ticks.peek(ticks_at::watchdog + ticks_at::cycles), 12u);
  CHECK(!board.model.enabled()); // it waits for start()
  // Of the three things that pause it after a reset, a debugger at core 1 is one no more.
  CHECK_EQ(board.model.registers.peek(rp2350::watchdog_regs::ctrl::offset) >> 24, 3u);
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("watchdog: each start begins the count again, and without one it ends") {
  bench board;
  REQUIRE(board.dog.prepare(12));
  REQUIRE(board.dog.start(8'000'000));
  for (int second = 0; second < 30; ++second) {
    board.model.tick(7'999'999);
    CHECK(!board.model.ended);
    REQUIRE(board.dog.start(8'000'000));
  }
  board.model.tick(7'999'999);
  CHECK(!board.model.ended);
  board.model.tick(1);
  CHECK(board.model.ended);
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("watchdog: stop() ends the count, and start() begins a new one") {
  bench board;
  REQUIRE(board.dog.prepare(12));
  REQUIRE(board.dog.start(1'000));
  board.dog.stop();
  board.model.tick(5'000);
  CHECK(!board.model.ended);
  REQUIRE(board.dog.start(2'000));
  board.model.tick(1'999);
  CHECK(!board.model.ended);
}

TEST_CASE("watchdog: a time that it cannot count is refused, and the count goes on") {
  bench board;
  REQUIRE(board.dog.prepare(12));
  REQUIRE(board.dog.start(1'000));
  CHECK(!board.dog.start(0));
  CHECK(!board.dog.start(rp2350::watchdog_max_us + 1));
  CHECK_EQ(board.model.left(), 1'000u);
  CHECK(board.dog.start(rp2350::watchdog_max_us));
  CHECK_EQ(board.model.left(), 16'777'215u);
}

TEST_CASE("watchdog: prepare() stops one that an earlier program left running") {
  bench board;
  REQUIRE(board.dog.start(1'000));
  REQUIRE(board.dog.prepare(12));
  board.model.tick(5'000);
  CHECK(!board.model.ended);
}

TEST_CASE("watchdog: without its tick it would never end, and prepare() says so") {
  bench board(false);
  CHECK(!board.dog.prepare(12));
}

TEST_CASE("watchdog: why the chip started") {
  bench board;
  CHECK(!board.dog.started_the_chip());
  board.model.registers.poke(rp2350::watchdog_regs::reason::offset, 2); // forced, not by the count
  CHECK(!board.dog.started_the_chip());
  board.model.registers.poke(rp2350::watchdog_regs::reason::offset, 1);
  CHECK(board.dog.started_the_chip());
}
