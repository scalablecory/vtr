// Says in words why a TMP117 gives no temperature, and tries each fault on the model.
#include "../tests/tmp117_model.hpp"
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/ti/tmp117.hpp>

using vtr::serial_bus::device_error;

// guide: why
const char* why(device_error e) {
  switch (e) {
  case device_error::nak_address:
    return "nothing at this address: check the wiring and the address pin";
  case device_error::wrong_id:
    return "another part answers at this address";
  case device_error::not_ready:
    return "the sensor answers but does not get ready";
  case device_error::bad_value:
    return "a temperature that no TMP117 measures: check the wiring";
  case device_error::verify_failed:
    return "the sensor did not keep the settings: configure it again";
  case device_error::out_of_range:
    return "the program asked for a setting that the part does not have";
  default:
    return "the bus failed: try again";
  }
}
// guide: end

void report(const char* fault, auto& bus, auto& delay, vtr::ti::tmp117::config settings = {}) {
  vtr::ti::tmp117::sensor sensor(bus, delay);
  const auto found = sensor.probe();
  const auto set = found ? sensor.configure(settings) : std::unexpected(found.error());
  const auto reading = set ? sensor.measure() : std::unexpected(set.error());
  std::printf("%-12s %s\n", fault, reading ? "a temperature" : why(reading.error()));
}

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::ti::model::tmp117_model part(clock);
  controller.attach(0x48, part);
  vtr::serial_bus::i2c_device bus(controller, 0x48);

  report("healthy:", bus, clock);
  // guide: faults
  part.nak = true;
  report("unplugged:", bus, clock);
  part.nak = false;

  part.device_id = 0x0190;
  report("other part:", bus, clock);
  part.device_id = 0x0117;

  part.never_converts = true;
  report("stuck:", bus, clock);
  part.never_converts = false;

  part.celsius = 200;
  report("nonsense:", bus, clock);
  part.celsius = 25;

  report("bad setting:", bus, clock, {.cycle = 8});

  controller.inject(
      {.transaction = controller.transactions(), .error = vtr::serial_bus::bus_error::arbitration});
  report("bus glitch:", bus, clock);

  // Settings written while the part still starts up, by a program that did not probe().
  part.power_on();
  vtr::ti::tmp117::sensor hasty(bus, clock);
  if (const auto set = hasty.configure({.cycle = 1}); !set)
    std::printf("%-12s %s\n", "no probe():", why(set.error()));
  // guide: end
}
