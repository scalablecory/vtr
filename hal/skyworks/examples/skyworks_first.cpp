// A clock chip that starts, and is then trimmed: an Si5340 on a simulated bus, with a model
// of the chip on it.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/skyworks/si534x.hpp>
#include <vtr/skyworks/testing/si5340_model.hpp> // the model: only main needs it

namespace si534x = vtr::skyworks::si534x;

// Starts the chip and turns its outputs on. `plan` is what the chip is to do.
bool start_clock(auto& chip, std::span<const si534x::reg_write> plan) {
  const auto done = chip.bring_up(plan).and_then([&](auto) { return chip.enable_outputs(true); });
  if (!done)
    std::printf("the clock chip: %s\n", describe(done.error()));
  return done.has_value();
}

int main() {
  // The bench: a clock, an I2C controller, and the chip at its address.
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::skyworks::testing::si5340_model part(clock);
  controller.attach(0x74, part);

  // From here on, as on a board, but for the plan: these three registers are for the model. A
  // real plan has hundreds, and a program writes it for you.
  constexpr std::array<si534x::reg_write, 3> plan{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3b}}};
  vtr::serial_bus::i2c_device bus(controller, 0x74);
  si534x::synth chip(bus, clock);
  if (!start_clock(chip, plan))
    return 1;
  std::printf("%.3f Hz\n", part.frequency());

  // Divider 0, up to 20 ppm faster or slower than it runs now. Open it once, after the start.
  auto output = si534x::dco<decltype(chip)>::open(chip, 0, 20e-6);
  if (!output)
    return 1;
  if (const auto trimmed = output->set_offset(-1.0 / 86'400)) // the clock gains a second a day
    std::printf("%.3f Hz, %+.3f ppm\n", part.frequency(), *trimmed * 1e6);

  part.nak = true; // nobody answers
  start_clock(chip, plan);
}
