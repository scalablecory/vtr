// A thermometer on a TMP117, run on a simulated bus with a model of the sensor on it.
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/ti/testing/tmp117_model.hpp> // the model: only this file's main needs it
#include <vtr/ti/tmp117.hpp>

// The program. On a board, `bus` is the sensor on your I2C controller and `delay` your timer.
void show_temperature(auto& bus, auto& delay) {
  vtr::ti::tmp117::sensor sensor(bus, delay);
  if (!sensor.probe()) {
    std::puts("no TMP117 answers");
    return;
  }
  if (const auto reading = sensor.measure())
    std::printf("%.2f C\n", reading->celsius());
  else
    std::puts("the TMP117 gives no reading");
}

// The bench: a room, a finger on the sensor, a broken sensor, a loose wire.
int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::ti::testing::tmp117_model part(clock);
  controller.attach(0x48, part);
  vtr::serial_bus::i2c_device bus(controller, 0x48);

  part.celsius = 21.5;
  show_temperature(bus, clock);
  part.celsius = 31.25;
  show_temperature(bus, clock);
  part.never_converts = true;
  show_temperature(bus, clock);
  part.nak = true;
  show_temperature(bus, clock);
}
