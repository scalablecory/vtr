// The rangefinder on a simulated bus, with a model of the converter on it.
#include "sciosense_range.hpp"

#include <cstdio>
#include <vtr/sciosense/testing/as6500_model.hpp> // the model: only this file needs it
#include <vtr/serial_bus/sim.hpp>

namespace as6500 = vtr::sciosense::as6500;

int main() {
  // The bench: a clock, an SPI controller with one chip select, the converter behind it.
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::spi_controller<1> controller;
  vtr::sciosense::testing::as6500_model part(clock);
  controller.attach(0, part);

  // From here on, as on a board.
  vtr::serial_bus::spi_device bus(
      controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});
  as6500::tdc tdc(bus, clock);
  // The inputs STOP1 and STOP2, a bit for each, and not the pin RSTIDX, which nothing drives.
  if (const auto started = tdc.start({.stops = 0b0011, .rstidx_pin = false}); !started) {
    std::puts(describe(started.error()));
    return 1;
  }

  // The laser, and what stands in its way: a step of the converter is 0.15 mm.
  std::uint32_t period = 0;
  const auto aim = [&](const char* at, double metres) {
    const auto fire = [&] {
      period += 1000;
      part.stop(0, period, 40'000); // an edge on STOP1: the model counts the inputs from 0
      const auto back = 40'000 + static_cast<std::uint32_t>(metres / 149.896'229e-6 + 0.5);
      if (metres > 0)
        part.stop(1, period + back / 100'000, back % 100'000);
    };
    if (const auto away = distance(tdc, clock, fire))
      std::printf("%-15s %9.4f m\n", at, *away);
    else
      std::printf("%-15s %s\n", at, away.error());
  };
  aim("a wall", 12.345);
  aim("1 mm further", 12.346);
  aim("a church", 853.2);
  aim("the sky", 0);
  part.absent = true;
  aim("a loose wire", 12.345);
  part.absent = false;
  part.miso_stuck_low = true; // the converter's data output touches ground
  aim("a short circuit", 12.345);
}
