// Waits for a chip that says "I have something for you" by holding a line low, and does not
// wait for ever.
#include <cstdio>
#include <vtr/exec/run.hpp>
#include <vtr/gpio/level.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>

namespace gpio = vtr::gpio;

// guide: ready
// Waits until the chip holds the line low, for 100 ms at most: `timed_out` when it did not.
vtr::task<gpio::result<void>> ready(vtr::io::timer_service auto& time,
                                    gpio::level_input auto& line) {
  co_return co_await vtr::io::within(time, vtr::time::milliseconds(100),
                                     [&](auto stop) { return line.wait_level(false, stop); });
}
// guide: end

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  gpio::sim::bank<8> pins;
  auto line = pins.take_input(2, gpio::pull::up);
  if (!line)
    return 1;
  pins.drive(2, false); // it was ready before anybody asked
  world.after(vtr::time::milliseconds(30), [&] { pins.drive(2, false); });
  for (int i = 0; i < 3; ++i) {
    const auto there = vtr::exec::run(time, ready(time, *line), world, pins);
    std::printf("%3lld ms: %s\n", static_cast<long long>(time.now().ns / 1'000'000),
                there ? "a value" : describe(there.error()));
    if (there)
      pins.drive(2, true); // reading the value makes the chip let go
  }

  // guide: claims
  if (const auto again = pins.take_input(2); !again)
    std::printf("pin 2: %s\n", describe(again.error()));
  if (const auto outside = pins.take_output(8, false); !outside)
    std::printf("pin 8: %s\n", describe(outside.error()));
  // guide: end
}
