// The lamp of ti_lamp.hpp on models: a thermometer that is plugged in late, gets warm and comes
// off again, and a button that is pressed, held and then fails.
#include "ti_lamp.hpp"

#include <cstdio>
#include <utility>
#include <vtr/exec/run.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>

using vtr::time::milliseconds;

int main() {
  // guide: bench
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  vtr::serial_bus::sim::clock measures; // the thermometer's own time
  vtr::ti::testing::tmp117_model part(measures);
  vtr::serial_bus::sim::i2c_controller<1> wire;
  vtr::paged_buffer_pool<> buffers(16); // before the bus
  vtr::i2c::immediate bus(wire, 400'000);
  auto chip = vtr::i2c::chip_at(bus, buffers, 0x48, 400'000);
  vtr::gpio::sim::bank<32> pins;
  auto lamp = pins.take_output<17>(true);
  auto button = pins.take_input<4>(vtr::gpio::pull::up);
  if (!wire.attach(0x48, part) || !chip || !lamp || !button)
    return 1;
  vtr::ti::tmp117::thermometer sensor(*std::move(chip), time);

  const auto at = [&](int ms, auto what) { world.after(milliseconds(ms), what); };
  for (int second = 0; second < 11; ++second)
    at(1000 * second + 500, [&, second] {
      std::printf("%2d s: %.1f C, the lamp is %s\n", second, part.celsius,
                  pins.level(17) ? "on" : "off");
      measures.advance(1'000'000);
    });
  const auto press = [&](int from, int until) {
    at(from, [&] { pins.drive(4, false); });
    at(until, [&] { pins.drive(4, true); });
  };

  part.nak = true; // not plugged in yet
  part.celsius = 25;
  at(600, [&] { part.nak = false; });
  at(2600, [&] { part.celsius = 30.5; });
  press(3600, 3700);
  press(4600, 5600); // held: the limit is 30 again
  at(6600, [&] { part.celsius = 25; });
  at(7600, [&] { button->disarm(); }); // the button fails
  at(8600, [&] { part.nak = true; });  // the thermometer comes off, for a second
  at(9600, [&] { part.nak = false; });
  // guide: end

  vtr::io::cancel_source stop;
  at(10'900, [&] { stop.request_cancel(); });
  const auto say = [](const char* text) { std::printf("      %s\n", text); };
  struct {
    void start(vtr::time::duration) {}
  } dog; // models hang nobody up
  vtr::exec::run(time, guard(time, sensor, *button, *lamp, dog, say, stop.token()), world, pins,
                 bus);
}
