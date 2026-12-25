// What a program sees of an AS6500 that is missing, half connected, or given too much.
#include <cstdio>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/sciosense/as6500.hpp>
#include <vtr/sciosense/testing/as6500_model.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace as6500 = vtr::sciosense::as6500;
using vtr::gpsdo::tdc_raw;

namespace {

void start(const char* when, auto& tdc) {
  const auto started = tdc.start({.stops = 0b0001, .rstidx_pin = false});
  std::printf("%-15s %s\n", when, started ? "it measures" : describe(started.error()));
}

// guide: read
void read(const char* when, auto& tdc) {
  unsigned edges = 0;
  const auto drained = tdc.drain([&](unsigned, tdc_raw) { ++edges; });
  std::printf("%-15s %u edges", when, edges); // those that came before a failure count too
  if (!drained)
    std::printf(", then: %s", describe(drained.error()));
  else if (drained->full != 0)
    std::printf(", and more may be lost");
  std::puts("");
}
// guide: end

} // namespace

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::spi_controller<1> controller;
  vtr::sciosense::testing::as6500_model part(clock);
  controller.attach(0, part);
  vtr::serial_bus::spi_device bus(
      controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});
  as6500::tdc tdc(bus, clock);

  // guide: faults
  part.absent = true;
  start("not there:", tdc);
  part.absent = false;

  part.ignore_config_writes = true; // its data input is not connected
  start("deaf:", tdc);
  part.ignore_config_writes = false;

  start("connected:", tdc);
  const auto edges = [&](unsigned count) {
    for (unsigned i = 0; i < count; ++i)
      part.stop(0, 100 * i, 0);
  };
  edges(3);
  read("three edges:", tdc);
  edges(50);
  read("fifty at once:", tdc);

  edges(2); // these two are not taken either
  read("right after:", tdc);

  edges(3); // the second is lost: the transfer that fetches it fails after its last byte
  controller.inject({.transaction = controller.transactions() + 1,
                     .at_byte = 25,
                     .error = vtr::serial_bus::bus_error::timeout});
  read("bus trouble:", tdc);
  read("once more:", tdc);

  part.power_on(); // its power was gone for a moment
  edges(3);
  read("power back:", tdc); // an input without edges looks the same, so ask:
  const auto still = tdc.check();
  std::printf("%-15s %s\n", "asked:", still ? "it measures" : describe(still.error()));

  start("started again:", tdc);
  part.miso_stuck_low = true; // its data output touches ground
  read("short circuit:", tdc);
  // guide: end
}
