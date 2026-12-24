// A clock chip that starts, and is then trimmed: an Si5340 on a simulated bus, with a model
// of the chip on it.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/skyworks/si534x.hpp>
#include <vtr/skyworks/testing/si5340_model.hpp> // the model: only main needs it

namespace si534x = vtr::skyworks::si534x;

// The program. On a board, `bus` is the chip on your I2C controller and `delay` your timer;
// `plan` is what the chip is to do, `trim` how much faster its first output is to run.
bool start_clock(auto& bus, auto& delay, std::span<const si534x::reg_write> plan, double trim) {
  si534x::synth chip(bus, delay);
  auto done = chip.bring_up(plan).and_then([&](auto) { return chip.enable_outputs(true); });
  if (done) {
    if (auto output = si534x::dco<decltype(chip)>::open(chip, 0, 20e-6)) // at most 20 ppm off
      done = output->set_offset(trim).transform([](double) {});
    else
      done = std::unexpected(output.error());
  }
  if (!done)
    std::printf("the clock chip: %s\n", describe(done.error()));
  return done.has_value();
}

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::skyworks::testing::si5340_model part(clock);
  controller.attach(0x74, part);
  vtr::serial_bus::i2c_device bus(controller, 0x74);

  // Three registers, for the model. A real plan has hundreds, and a program writes it for you.
  constexpr std::array<si534x::reg_write, 3> plan{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3b}}};

  if (start_clock(bus, clock, plan, 0))
    std::printf("%.3f Hz\n", part.frequency());
  if (start_clock(bus, clock, plan, -1.0 / 86'400)) // the clock it drives gains a second a day
    std::printf("%.3f Hz\n", part.frequency());
  part.nak = true;
  start_clock(bus, clock, plan, 0);
}
