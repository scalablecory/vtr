// What bringing an Si5340 up says when the chip, its place or the plan is wrong.
#include <array>
#include <cstdio>
#include <span>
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
  constexpr std::array<si534x::reg_write, 3> plan{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3b}}};

  // guide: faults
  const auto start = [&](const char* when, std::span<const si534x::reg_write> list) {
    part.power_on();
    si534x::synth chip(bus, clock);
    const auto from = clock.now_us();
    const auto found = chip.bring_up(list);
    std::printf("%-12s %s (%llu ms)\n", when, found ? "the clock runs" : describe(found.error()),
                static_cast<unsigned long long>((clock.now_us() - from) / 1000));
  };
  start("healthy:", plan);

  part.nak = true;
  start("not there:", plan);
  part.nak = false;

  part.never_ready = true;
  start("not ready:", plan);
  part.never_ready = false;

  part.never_locks = true; // no crystal, or a plan for another one
  start("no lock:", plan);
  part.never_locks = false;

  const std::array<si534x::reg_write, 2> whole{{{0x0b24, 0xc0}, {0x0112, 0x06}}};
  start("wrong plan:", whole); // the export's preamble is still in it
  // guide: end
}
