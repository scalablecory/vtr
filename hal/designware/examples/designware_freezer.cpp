// The thermometer of designware_freezer.hpp on a PC: a model of the I2C block, and what can
// happen to a sensor at the end of a cable.
#include "designware_freezer.hpp"

#include <array>
#include <cstdio>
#include <vtr/designware/i2c.hpp>
#include <vtr/designware/testing/drive.hpp> // the models: only this file needs them
#include <vtr/designware/testing/i2c_model.hpp>

namespace designware = vtr::designware;
namespace i2c = vtr::i2c;
using designware::testing::i2c_model;

// The bench: what the sensor does with each byte.
struct tmp117 final : i2c::sim::target {
  int steps = -2336; // -18.25 degrees
  bool plugged_in = true;
  int sent = 0;
  bool start(bool) noexcept override { return plugged_in; }
  bool write(std::uint8_t reg) noexcept override {
    sent = 0;
    return reg == 0;
  }
  std::uint8_t read(bool) noexcept override {
    return static_cast<std::uint8_t>(sent++ == 0 ? steps >> 8 : steps);
  }
};

vtr::task<void> show(const char* when, i2c::device auto& sensor, vtr::lease buffer) {
  const auto now = co_await freezer::ask(sensor, std::move(buffer));
  if (now)
    std::printf("%s: %.2f C\n", when, *now);
  else
    std::printf("%s: %s\n", when, now.error());
}

int main() {
  std::array<std::byte, 3> storage; // outlives the bus that writes to it
  i2c_model block;
  tmp117 part;
  block.connect(0x48, part);

  designware::i2c_controller bus(i2c_model::bus(block), block.clock, {.clock_hz = 200'000'000},
                                 i2c_model::lines{&block}); // the two wires, for the driver to free
  if (!bus.start())
    return 1;
  auto sensor = bus.attach({.address = i2c::address::seven(0x48), .max_hz = 400'000});
  if (!sensor)
    return 1;
  const auto log = [&](const char* when) {
    designware::testing::drive(bus, block, show(when, *sensor, vtr::lease::borrow(storage)));
  };

  log("noon");
  block.set_sda_hold(5); // it missed a clock, waits for five more, and holds a wire down
  log("one o'clock");
  std::printf("  times that the driver freed the wires: %d\n",
              static_cast<int>(bus.stats().recoveries));
  part.plugged_in = false;
  log("two o'clock");
  block.set_sda_hold(-1); // water in the plug
  log("three o'clock");
  block.set_sda_hold(0);
  part.plugged_in = true;
  log("four o'clock");
}
