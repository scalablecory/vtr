// A lamp with one button: a short press makes it brighter, a long one switches it off. On
// simulated pins.
#include <cstdio>
#include <vtr/coro/task.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/gpio/button.hpp>
#include <vtr/gpio/sim.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>

namespace gpio = vtr::gpio;
namespace io = vtr::io;
using vtr::time::milliseconds;

// guide: dimmer
// `show` is told how bright the lamp is to be, 0 to 3. Returns why it ended.
vtr::task<gpio::error> dimmer(io::timer_service auto& time, gpio::edge_input auto& pin, auto& show,
                              io::cancel_token stop) {
  gpio::button button(pin, time);
  for (int level = 0;;) {
    if (const auto press = co_await button.pressed(stop); !press)
      co_return press.error();
    const auto up = co_await io::within(time, milliseconds(800), stop,
                                        [&](auto end) { return button.released(end); });
    if (!up && up.error() != gpio::error::timed_out)
      co_return up.error();
    level = up ? level % 3 + 1 : 0; // held for longer: off
    show(level);
  }
}
// guide: end

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  gpio::sim::bank<32> pins;
  auto pin = pins.take_input(4, gpio::pull::up);
  if (!pin)
    return 1;

  const auto press = [&](int at, int until) {
    world.after(milliseconds(at), [&pins] { pins.drive(4, false); });
    world.after(milliseconds(until), [&pins] { pins.drive(4, true); });
  };
  press(100, 200);
  press(500, 600);
  press(1000, 3000); // long
  press(4000, 4100);
  io::cancel_source stop;
  world.after(milliseconds(5000), [&] { stop.request_cancel(); });

  const auto show = [&](int level) {
    std::printf("%4lld ms: %d of 3\n", static_cast<long long>(time.now().ns / 1'000'000), level);
  };
  std::puts(describe(vtr::exec::run(time, dimmer(time, *pin, show, stop.token()), world, pins)));
}
