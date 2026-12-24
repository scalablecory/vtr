// Reads a TMP117 from a program's own loop, which never stands still for the conversion.
#include "../tests/tmp117_model.hpp"
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/ti/tmp117.hpp>

namespace tmp117 = vtr::ti::tmp117;

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::ti::model::tmp117_model part(clock);
  part.celsius = -4.125;
  controller.attach(0x48, part);
  vtr::serial_bus::i2c_device bus(controller, 0x48);

  tmp117::sensor sensor(bus, clock);
  // guide: loop
  if (!sensor.probe() ||
      !sensor.configure(
          {.conversion_mode = tmp117::mode::shutdown, .average = tmp117::averaging::x32}) ||
      !sensor.start_one_shot())
    return 1;
  for (int turn = 1;; ++turn) {
    clock.advance(1000); // the rest of the program: a millisecond of it each turn
    const auto ready = sensor.data_ready();
    if (!ready)
      return 1; // the bus failed
    if (*ready) {
      if (const auto reading = sensor.read())
        std::printf("%.3f C, after %d turns of the loop\n", reading->celsius(), turn);
      break;
    }
  }
  // guide: end
}
