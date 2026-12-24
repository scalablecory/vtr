// The lamp switch on simulated pins, with a button whose contacts bounce, and one that hangs.
#include "gpio_lamp.hpp"

#include <cstdio>
#include <vtr/exec/event_loop.hpp>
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

vtr::task<void> show_end(vtr::task<gpio::error> work) {
  const gpio::error end = co_await std::move(work);
  std::puts(end == gpio::error::canceled ? "stopped" : "failed");
}

int main() {
  // guide: bench
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  gpio::sim::bank<32> pins;
  auto button = pins.take_input(4, gpio::pull::up);
  if (!button)
    return 1;

  // A finger: contact at 100 ms, off again at 400, and each time four bounces.
  const auto press = [&](int at, int until) {
    for (int bounce = 0; bounce <= 4; ++bounce) {
      world.after(milliseconds(at + 2 * bounce), [&] { pins.drive(4, false); });
      world.after(milliseconds(until + 2 * bounce), [&] { pins.drive(4, true); });
      if (bounce < 4) {
        world.after(milliseconds(at + 2 * bounce + 1), [&] { pins.drive(4, true); });
        world.after(milliseconds(until + 2 * bounce + 1), [&] { pins.drive(4, false); });
      }
    }
  };
  press(100, 400);
  press(700, 750);
  world.after(milliseconds(900), [&] { pins.stick(4, false); }); // a short to ground
  // guide: end

  // guide: run
  vtr::io::cancel_source stop;
  world.after(milliseconds(2000), [&] { stop.request_cancel(); });
  shown_lamp lamp{executor};
  vtr::exec::run(executor, show_end(lamp_switch(executor, *button, lamp, stop.token())), world,
                 pins);
  // guide: end
}
