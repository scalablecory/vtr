// The fan of pwm_cooler.hpp on a simulated thermometer and timer: the box gets warm, the
// thermometer comes off, the timer fails, and the thermometer stops while it still answers.
#include "pwm_cooler.hpp"

#include <cstdio>
#include <utility>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pwm/inverted.hpp>
#include <vtr/pwm/sim.hpp>
#include <vtr/serial_bus/driver.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>

int main() {
  vtr::io::cancel_source stop;
  // guide: bench
  vtr::serial_bus::sim::clock measures; // the thermometer's own time
  vtr::ti::testing::tmp117_model part(measures);
  vtr::serial_bus::sim::i2c_controller<1> wire;
  vtr::pwm::sim::controller<1> timer({.clock_hz = 19'200'000});
  vtr::fixed_buffer_pool<16, 1> buffers;
  vtr::i2c::immediate bus(wire, 100'000);
  auto chip = vtr::i2c::chip_at(bus, buffers, 0x48, 100'000);
  auto fan = vtr::pwm::attach_inverted(timer, 0);
  if (!wire.attach(0x48, part) || !chip || !fan)
    return 1;
  // An earlier program has stopped the thermometer, which still has its value of then.
  measures.advance(1'000'000);
  vtr::serial_bus::i2c_device before(wire, 0x48);
  if (!before.write(vtr::serial_bus::bytes(0x01, 0x06, 0x20)))
    return 1;

  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  vtr::ti::tmp117::thermometer thermometer(*std::move(chip), time);
  struct {
    void start(vtr::time::duration) {}
  } dog; // nothing here can hang
  int second = 0;
  for (const double celsius : {25.0, 38.0, 50.0, 38.0, 38.0, 25.0, 50.0, 38.0, 38.0}) {
    world.after(vtr::time::milliseconds(1000 * second + 500), [&, second, celsius] {
      const auto now = fan->current();
      std::printf("%d s: %.0f %%\n", second, 100.0 * now.duty_ns / now.period_ns);
      part.celsius = celsius;
      part.nak = second == 3; // it comes off, for a second
      if (second == 4)
        timer.fail_next(vtr::pwm::error::fault);
      part.never_converts = second == 6; // it answers, but measures no more
      measures.advance(1'000'000);
    });
    ++second;
  }
  // guide: end
  world.after(vtr::time::milliseconds(8900), [&] { stop.request_cancel(); });
  vtr::exec::run(
      time,
      cool(
          time, thermometer, *fan, dog, [](const char* text) { std::puts(text); }, stop.token()),
      world, bus, timer);
  std::printf("the end: %.0f %%\n", 100.0 * fan->current().duty_ns / fan->current().period_ns);
}
