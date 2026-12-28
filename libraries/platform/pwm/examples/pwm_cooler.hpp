// Cools a box: a fan that turns faster the warmer it gets. pwm_cooler.cpp runs it on a
// simulated thermometer and timer, pwm_pi.cpp on a Raspberry Pi, pwm_pico2.hpp on a Pico 2.
#pragma once

#include <algorithm>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/pwm/say.hpp>
#include <vtr/ti/tmp117_thermometer.hpp>
#include <vtr/time/time.hpp>

// guide: cool
// The part of its full speed at which the fan turns: 0.3 up to 30 degrees, and 1 from 50 on. Take
// for 0.3 the lowest at which your fan still turns.
constexpr double speed_at(double celsius) {
  return std::clamp(0.3 + (celsius - 30) * 0.035, 0.3, 1.0);
}

// Looks at the thermometer, a TMP117, and sets the fan, once a second until `stop`, which leaves
// it at full speed. `dog` starts the board anew when no speed was set for eight seconds: a fan goes
// on by itself, at the speed that it had.
// A thermometer that has come loose measures the room, and keeps the fan slow. And nothing here
// sees whether the fan turns: what overheats without it needs a cut-out of its own.
vtr::task<void> cool(auto& time, auto& thermometer, vtr::pwm::channel auto& fan, auto& dog,
                     void (*say)(const char*), vtr::io::cancel_token stop = {}) {
  bool was_set = true;
  while (!stop.requested()) {
    if (was_set)
      dog.start(vtr::time::seconds(8));
    const auto now = co_await thermometer.latest({.cycle = 2}); // four measurements a second
    if (!now)
      say(describe(now.error()));

    const double speed = now ? speed_at(now->celsius()) : 1; // full while nobody knows
    const auto set = co_await fan.apply(vtr::pwm::duty(25'000, speed));
    was_set = set.has_value();
    if (!was_set)
      say(describe(set.error())); // the fan goes on as it did
    co_await vtr::io::pause_until(time, time.now() + vtr::time::seconds(1), stop);
  }
  if (const auto full = co_await fan.apply(vtr::pwm::duty(25'000, 1)); !full)
    say(describe(full.error()));
}
// guide: end
