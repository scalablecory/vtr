// Target program of decision 0243: a button that bounces, one that is held, one whose wire
// touches ground, and a chip that does not answer in time. In no CMakeLists.txt: it does not
// compile until the calls exist.
#include "gpio_target.hpp"

#include <cstdio>
#include <vtr/exec/run.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/sim/world.hpp>

using vtr::time::milliseconds;

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  target::gpio::sim::bank<32> pins;
  auto button = pins.take_input(4, target::gpio::pull::up);
  auto lamp = pins.take_output(17, false);
  auto line = pins.take_input(2, target::gpio::pull::up);
  if (!button || !lamp || !line)
    return 1;

  // The bench: a contact that opens and closes five times in 5 ms, each time it moves.
  const auto move = [&](int at_ms, bool down) {
    for (int i = 0; i < 5; ++i)
      world.after(milliseconds(at_ms + i), [&pins, up = (i % 2 == 0) != down] { //
        pins.drive(4, up);
      });
  };
  const auto show = [&](int at_ms, const char* when) {
    world.after(milliseconds(at_ms), [&pins, when] {
      std::printf("%-22s lamp %s\n", when, pins.level(17) ? "on" : "off");
    });
  };
  vtr::io::cancel_source stop;
  move(100, true), show(150, "pressed:");
  move(300, false), show(350, "let go:");
  move(400, true), show(9000, "held for nine seconds:"); // or its wire touches ground
  world.after(milliseconds(9500), [&] { stop.request_cancel(); });
  // `run` gives back what the task returned.
  const auto why =
      vtr::exec::run(time, target::lamp_switch(time, *button, *lamp, stop.token()), world, pins);
  std::printf("the lamp's task ended: %s\n", describe(why));

  const auto early = vtr::exec::run(time, target::ready(time, *line), world, pins);
  std::printf("nothing on the line:   %s\n", early ? "?" : describe(early.error()));
  world.after(milliseconds(30), [&] { pins.drive(2, false); });
  const auto then = vtr::exec::run(time, target::ready(time, *line), world, pins);
  std::printf("held low after 30 ms:  %s\n", then ? "ready" : describe(then.error()));
}
// Prints:
//   pressed:               lamp on
//   let go:                lamp on
//   held for nine seconds: lamp off
//   the lamp's task ended: canceled
//   nothing on the line:   it did not answer in time
//   held low after 30 ms:  ready
