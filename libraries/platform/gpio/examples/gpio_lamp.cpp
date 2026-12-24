// The lamp switch on simulated pins, with a button whose contacts bounce, and one that hangs.
#include "gpio_lamp.hpp"

#include <cstdio>
#include <vtr/exec/run.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/sim/world.hpp>

namespace gpio = vtr::gpio;
using vtr::time::milliseconds;

struct shown_lamp { // says when it changes
  vtr::exec::executor& time;
  void write(bool on) noexcept {
    std::printf("%4lld ms: %s\n", static_cast<long long>(time.now().ns / 1'000'000),
                on ? "on" : "off");
  }
};

int main() {
  // guide: bench
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  gpio::sim::bank<32> pins;
  auto button = pins.take_input(4, gpio::pull::up);
  if (!button)
    return 1;

  // A finger: the contacts close and open for 8 ms each time, and the button is down between.
  const auto press = [&](int at, int until) {
    for (int i = 0; i <= 8; ++i) {
      world.after(milliseconds(at + i), [&pins, up = i % 2 != 0] { pins.drive(4, up); });
      world.after(milliseconds(until + i), [&pins, up = i % 2 == 0] { pins.drive(4, up); });
    }
  };
  press(100, 400);
  press(700, 750);
  world.after(milliseconds(900), [&] { pins.stick(4, false); }); // a short to ground
  // guide: end

  // guide: run
  vtr::io::cancel_source stop;
  world.after(milliseconds(2000), [&] { stop.request_cancel(); });
  shown_lamp lamp{time};
  const gpio::error why =
      vtr::exec::run(time, lamp_switch(time, *button, lamp, stop.token()), world, pins);
  std::puts(describe(why));
  // guide: end
}
