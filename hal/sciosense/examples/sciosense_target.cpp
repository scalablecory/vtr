// Target program of decision 0243: a data line that touches ground is an error, not 68 edges
// that never were, and a converter that lost its power says so when it is asked. In no
// CMakeLists.txt: it does not compile until check() exists.
#include <cstdio>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/sciosense/as6500.hpp>
#include <vtr/sciosense/testing/as6500_model.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace as6500 = vtr::sciosense::as6500;

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::spi_controller<1> controller;
  vtr::sciosense::testing::as6500_model part(clock);
  controller.attach(0, part);
  vtr::serial_bus::spi_device bus(
      controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});
  as6500::tdc tdc(bus, clock);
  const as6500::config one_input{.stops = 0b0001, .rstidx_pin = false};
  if (!tdc.start(one_input))
    return 1;

  const auto look = [&](const char* when) {
    unsigned edges = 0;
    const auto drained = tdc.drain([&](unsigned, vtr::gpsdo::tdc_raw) { ++edges; });
    std::printf("%-15s %u edges, %s\n", when, edges, drained ? "ok" : describe(drained.error()));
  };
  part.stop(0, 100, 0);
  look("connected:");

  part.miso_stuck_low = true; // its data output touches ground
  look("short circuit:");
  part.miso_stuck_low = false;

  part.power_on(); // its power was gone for a moment, and with it what it was to do
  part.stop(0, 200, 0);
  look("power back:"); // the converter is silent, and so is a wire without edges
  const auto still = tdc.check();
  std::printf("%-15s %s\n", "asked:", still ? "ok" : describe(still.error()));
}
// Prints:
//   connected:      1 edges, ok
//   short circuit:  0 edges, another part answers here, or nothing is connected: check the wiring
//   power back:     0 edges, ok
//   asked:          the device lost its settings: start it again
