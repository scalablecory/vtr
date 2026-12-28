// A lamp that says it is too warm: a TMP117 thermometer and a button that sets the limit.
// ti_lamp.cpp runs it on models, and pico2_heat_lamp (platforms/rp2350-pico2/examples) is its
// program for a Raspberry Pi Pico 2. Nothing here names a chip but the thermometer.
#pragma once

#include <algorithm>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/gpio/button.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>
#include <vtr/ti/tmp117_thermometer.hpp>

// guide: lamp
constexpr double first_limit = 30, highest_limit = 40; // degrees

// Once a second: the lamp goes dark only for a new temperature that is not over `limit`. When
// nobody watches any more it is lit.
vtr::task<void> watch(auto& time, auto& sensor, vtr::gpio::digital_output auto& lamp,
                      const double& limit, void (*say)(const char*), vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    const auto now = co_await sensor.latest({.cycle = 2}); // four measurements a second
    lamp.write(!now || now->celsius() > limit);
    if (!now)
      say(describe(now.error()));
    co_await vtr::io::pause_until(time, time.now() + vtr::time::seconds(1), stop);
  }
  lamp.write(true);
}

// A short press puts the limit up by a degree, up to the highest, a long one puts it back.
vtr::task<void> set_limit(auto& time, vtr::gpio::edge_input auto& pin, double& limit,
                          void (*say)(const char*), vtr::io::cancel_token stop) {
  vtr::gpio::button button(pin, time);
  for (;;) {
    auto got = co_await button.pressed(stop);
    if (got)
      got = co_await vtr::io::within(time, vtr::time::milliseconds(800), stop,
                                     [&](auto end) { return button.released(end); });
    if (got)
      limit = std::min(limit + 1, highest_limit);
    else if (got.error() == vtr::gpio::error::timed_out) // it is still down
      limit = first_limit;
    else
      co_return say(describe(got.error()));
  }
}

// Both at once. A button that fails ends its own task, and the lamp goes on with the limit.
vtr::task<void> guard(auto& time, auto& sensor, auto& pin, auto& lamp, void (*say)(const char*),
                      vtr::io::cancel_token stop = {}) {
  double limit = first_limit;
  co_await vtr::when_all(watch(time, sensor, lamp, limit, say, stop),
                         set_limit(time, pin, limit, say, stop));
}
// guide: end
