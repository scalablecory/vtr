// A push button that switches a lamp on and off. gpio_lamp.cpp runs it on simulated pins,
// gpio_pi.cpp on a Raspberry Pi's.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/gpio/edge.hpp>

// guide: lamp
// The button connects its pin to ground, so pressed is low. Its contacts bounce: one press
// is a burst of edges. Returns the error that ended it, which is `canceled` when `stop` was
// requested.
vtr::task<vtr::gpio::error> lamp_switch(vtr::exec::executor& time,
                                        vtr::gpio::edge_input auto& button,
                                        vtr::gpio::digital_output auto& lamp,
                                        vtr::io::cancel_token stop) {
  if (const auto armed = button.arm(vtr::gpio::edge::both); !armed)
    co_return armed.error();
  bool on = false, was_pressed = false;
  for (;;) {
    if (const auto moved = co_await button.wait_edge(stop); !moved)
      co_return moved.error();
    for (bool quiet = false; !quiet && !stop.requested();) { // until 20 ms without an edge
      vtr::io::cancel_source over;
      const vtr::exec::executor::deadline end(time, over, time.now() + vtr::time::milliseconds(20));
      const auto again = co_await button.wait_edge(over.token());
      quiet = !again;
    }
    const bool pressed = !button.read();
    if (pressed && !was_pressed) {
      on = !on;
      lamp.write(on);
    }
    was_pressed = pressed;
  }
}
// guide: end
