// A push button that switches a lamp on and off. gpio_lamp.cpp runs it on simulated pins,
// gpio_pi.cpp on a Raspberry Pi's. Mirrored in hal/rp2350/examples/rp2350_house.hpp: change
// both.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/gpio/button.hpp>
#include <vtr/io/timer.hpp>

// guide: lamp
// The button connects its pin to ground. Returns why it ended: `canceled` when `stop` was
// requested, `unsupported` for a pin that cannot be waited for.
vtr::task<vtr::gpio::error> lamp_switch(vtr::io::timer_service auto& time,
                                        vtr::gpio::edge_input auto& pin,
                                        vtr::gpio::digital_output auto& lamp,
                                        vtr::io::cancel_token stop = {}) {
  vtr::gpio::button button(pin, time);
  for (bool on = true;; on = !on) {
    if (const auto press = co_await button.pressed(stop); !press)
      co_return press.error();
    lamp.write(on);
  }
}
// guide: end
