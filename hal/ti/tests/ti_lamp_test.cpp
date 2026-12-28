// The lamp of examples/ti_lamp.hpp where its example does not go: a button whose contacts never
// rest, and a program that ends while the lamp is dark.
#include "../examples/ti_lamp.hpp"

#include <utility>
#include <vtr/exec/run.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>

using namespace vtr;
using time::milliseconds;

namespace {

struct bench {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor time{vtr::time::clock_ref(clock)};
  serial_bus::sim::clock measures; // the thermometer's own time
  ti::testing::tmp117_model part{measures};
  serial_bus::sim::i2c_controller<1> wire;
  fixed_buffer_pool<16, 1> buffers;
  i2c::immediate<serial_bus::sim::i2c_controller<1>> bus{wire, 400'000};
  gpio::sim::bank<32> pins;
  io::cancel_source stop;

  // Runs the lamp for `seconds`. Whether it was lit half a second before the end, and after it.
  std::pair<bool, bool> run(int seconds) {
    auto lamp = pins.take_output<17>(true);
    auto button = pins.take_input<4>(gpio::pull::up);
    auto chip = i2c::chip_at(bus, buffers, 0x48, 400'000);
    REQUIRE(wire.attach(0x48, part));
    REQUIRE(chip.has_value());
    ti::tmp117::thermometer sensor(*std::move(chip), time);
    REQUIRE(lamp.has_value());
    REQUIRE(button.has_value());
    for (int second = 0; second < seconds; ++second)
      world.after(milliseconds(1000 * second + 900), [this] { measures.advance(1'000'000); });
    bool lit = false;
    world.after(milliseconds(1000 * seconds - 500), [&] { lit = pins.level(17); });
    world.after(milliseconds(1000 * seconds), [this] { stop.request_cancel(); });
    exec::run(
        time,
        guard(time, sensor, *button, *lamp, [](const char*) {}, stop.token()), world, pins, bus);
    return {lit, pins.level(17)};
  }
};

} // namespace

TEST_CASE("lamp: contacts that open and close for ever do not keep it dark when it is hot") {
  bench b;
  b.part.celsius = 41;
  for (int press = 0; press < 80; ++press) { // each of them a short press
    b.world.after(milliseconds(2000 + 100 * press), [&b] { b.pins.drive(4, false); });
    b.world.after(milliseconds(2040 + 100 * press), [&b] { b.pins.drive(4, true); });
  }
  CHECK(b.run(13).first);
}

TEST_CASE("lamp: the presses do put the limit up, by a degree each") {
  bench b;
  b.part.celsius = 32.5;
  for (int press = 0; press < 3; ++press) {
    b.world.after(milliseconds(2000 + 100 * press), [&b] { b.pins.drive(4, false); });
    b.world.after(milliseconds(2040 + 100 * press), [&b] { b.pins.drive(4, true); });
  }
  CHECK(!b.run(5).first); // 33 now
}

TEST_CASE("lamp: when its program ends the lamp is lit") {
  bench b;
  b.part.celsius = 25;
  const auto [before, after] = b.run(5);
  CHECK(!before);
  CHECK(after);
}
