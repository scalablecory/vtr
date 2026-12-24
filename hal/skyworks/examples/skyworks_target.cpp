// Target program of decision 0243: a clock chip that lost its power says so at the next trim,
// and gets started again. It compiles today, and prints something else: the second trim is
// "done" today, with its bytes in other registers. In no CMakeLists.txt until it is right.
#include <array>
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/skyworks/si534x.hpp>
#include <vtr/skyworks/testing/si5340_model.hpp>

namespace si534x = vtr::skyworks::si534x;

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::skyworks::testing::si5340_model part(clock);
  controller.attach(0x74, part);
  vtr::serial_bus::i2c_device bus(controller, 0x74);
  si534x::synth chip(bus, clock);
  constexpr std::array<si534x::reg_write, 3> plan{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3b}}};
  if (!chip.bring_up(plan) || !chip.enable_outputs(true))
    return 1;
  auto output = si534x::dco<decltype(chip)>::open(chip, 0, 20e-6);
  if (!output)
    return 1;

  const auto trim = [&](const char* when, double offset) {
    const auto done = output->set_offset(offset);
    std::printf("%-12s %s\n", when, done ? "done" : describe(done.error()));
    return done.has_value();
  };
  trim("running:", 5e-6);

  part.power_on(); // its power was gone for a moment
  clock.wait_us(20'000);
  if (!trim("power back:", 5e-6) && chip.bring_up(plan) && chip.enable_outputs(true))
    trim("again:", 5e-6);
}
// Prints:
//   running:     done
//   power back:  the device lost its settings: start it again
//   again:       done
