// The application's half of the target programs of decision 0243: a button that switches a
// lamp, and a wait with a limit. gpio_target.cpp runs both on simulated pins,
// hal/rp2350/examples/rp2350_target.cpp on a Pico 2. In no CMakeLists.txt: it does not compile
// until the calls exist.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/gpio/button.hpp>
#include <vtr/gpio/level.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>

namespace target {
namespace gpio = vtr::gpio;

// guide: lamp
// The button connects its pin to ground. Its contacts bounce, and one press counts once. Ends
// when `stop` is requested, or with the pins.
vtr::task<void> lamp_switch(vtr::io::timer_service auto& time, gpio::edge_input auto& pin,
                            gpio::digital_output auto& lamp, vtr::io::cancel_token stop = {}) {
  gpio::button button(pin, time);
  for (bool on = true; co_await button.pressed(stop); on = !on)
    lamp.write(on);
}
// guide: end

// guide: ready
// Waits for a chip that says "I have something for you" by holding a line low, for 100 ms at
// most. `canceled` when it did not.
vtr::task<gpio::result<void>> ready(vtr::io::timer_service auto& time,
                                    gpio::level_input auto& line) {
  co_return co_await vtr::io::within(time, vtr::time::milliseconds(100),
                                     [&](auto stop) { return line.wait_level(false, stop); });
}
// guide: end
} // namespace target
