// Reads a TMP117 from a program's own loop, which never stands still for the conversion, and
// gives up on a sensor that does not answer in time.
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>
#include <vtr/ti/tmp117.hpp>

namespace tmp117 = vtr::ti::tmp117;

// guide: loop
// The program's loop; `work` is what else it does, and takes a millisecond here.
void read_meanwhile(auto& sensor, const auto& clock, auto work) {
  if (!sensor.probe() ||
      !sensor.configure(
          {.conversion_mode = tmp117::mode::shutdown, .average = tmp117::averaging::x32}) ||
      !sensor.start_one_shot()) {
    std::puts("the sensor does not start");
    return;
  }
  const auto give_up = clock.now_us() + 1'000'000; // a second, twice what a conversion takes
  for (int turn = 1; clock.now_us() < give_up; ++turn) {
    work(turn);
    const auto ready = sensor.data_ready();
    if (ready && !*ready)
      continue;
    if (const auto reading = ready ? sensor.read() : std::unexpected(ready.error()))
      std::printf("%.3f C, after %d turns of the loop\n", reading->celsius(), turn);
    else
      std::printf("reading failed in turn %d\n", turn);
    return;
  }
  std::puts("no reading within a second");
}
// guide: end

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::ti::testing::tmp117_model part(clock);
  part.celsius = -4.125;
  controller.attach(0x48, part);
  vtr::serial_bus::i2c_device bus(controller, 0x48);
  tmp117::sensor sensor(bus, clock);

  read_meanwhile(sensor, clock, [&](int) { clock.advance(1000); });
  read_meanwhile(sensor, clock, [&](int turn) {
    clock.advance(1000);
    part.nak = turn == 100; // the wire comes off
  });
  part.nak = false;
  part.never_converts = true;
  read_meanwhile(sensor, clock, [&](int) { clock.advance(1000); });
  part.nak = true;
  read_meanwhile(sensor, clock, [&](int) { clock.advance(1000); });
}
