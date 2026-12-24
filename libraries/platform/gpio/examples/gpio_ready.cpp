// Waits for a chip that says "I have something for you" by holding a line low, and does not
// wait for ever.
#include <cstdio>
#include <optional>
#include <vtr/exec/event_loop.hpp>
#include <vtr/gpio/level.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/sim/world.hpp>

namespace gpio = vtr::gpio;

// guide: ready
// True once the chip holds the line low, false when it does not within `limit`, or why this
// pin cannot be waited for.
vtr::task<gpio::result<bool>> ready(vtr::exec::executor& time, gpio::level_input auto& line,
                                    vtr::time::duration limit) {
  vtr::io::cancel_source stop;
  const vtr::exec::executor::deadline end(time, stop, time.now() + limit);
  const auto low = co_await line.wait_level(false, stop.token());
  if (!low && low.error() != gpio::error::canceled)
    co_return std::unexpected(low.error());
  co_return low || !line.read(); // it may have come together with the limit
}
// guide: end

vtr::task<void> take_three(vtr::exec::executor& time, gpio::sim::bank<8>& pins,
                           gpio::level_input auto& line) {
  for (int i = 0; i < 3; ++i) {
    const auto there = co_await ready(time, line, vtr::time::milliseconds(100));
    if (!there)
      co_return;
    std::printf("%3lld ms: %s\n", static_cast<long long>(time.now().ns / 1'000'000),
                *there ? "a value" : "nothing");
    if (*there)
      pins.drive(2, true); // reading the value makes the chip let go
  }
}

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  gpio::sim::bank<8> pins;
  auto line = pins.take_input(2, gpio::pull::up);
  if (!line)
    return 1;
  pins.drive(2, false); // it was ready before anybody asked
  world.after(vtr::time::milliseconds(30), [&] { pins.drive(2, false); });
  vtr::exec::run(executor, take_three(executor, pins, *line), world, pins);

  // guide: claims
  const auto again = pins.take_input(2);
  std::puts(!again && again.error() == gpio::error::in_use ? "pin 2 is taken" : "?");
  const auto outside = pins.take_output(8, false);
  std::puts(!outside && outside.error() == gpio::error::invalid_argument ? "there is no pin 8"
                                                                         : "?");
  // guide: end
}
