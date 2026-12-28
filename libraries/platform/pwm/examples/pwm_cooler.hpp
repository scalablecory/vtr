// Cools a box: a fan that turns faster the warmer it gets. pwm_cooler.cpp runs it on a
// simulated thermometer and timer, pwm_pi.cpp on a Raspberry Pi.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <vtr/coro/task.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/pwm/say.hpp>
#include <vtr/ti/tmp117.hpp>

// guide: cool
// The part of its full speed at which the fan turns: 0.3 up to 30 degrees, and 1 from 50 on.
constexpr double speed_at(double celsius) {
  return std::clamp(0.3 + (celsius - 30) * 0.035, 0.3, 1.0);
}

// Looks at the thermometer, a TMP117, and sets the fan, once a second until `stop`.
vtr::task<void> cool(auto& time, vtr::i2c::chip auto& thermometer, vtr::pwm::channel auto& fan,
                     void (*say)(const char*), vtr::io::cancel_token stop = {}) {
  constexpr std::array again{std::byte{0x02}, std::byte{0x20}}; // measure once a second
  bool measures = false;
  while (!stop.requested()) {
    double speed = 1; // while nobody knows how warm it is
    if (!measures) {  // somebody may have stopped it: it would tell its last value for ever
      const auto begun = co_await vtr::i2c::write_register(thermometer, 0x01, again);
      measures = begun.has_value();
      if (!begun)
        say(describe(begun.error()));
    } else if (const auto bytes = co_await vtr::i2c::read_register<2>(thermometer, 0x00); !bytes) {
      say(describe(bytes.error()));
    } else if (const auto now = vtr::ti::tmp117::decode_temperature(*bytes); !now) {
      say(describe(now.error()));
    } else {
      speed = speed_at(now->celsius());
    }

    const auto set = co_await fan.apply(vtr::pwm::duty(25'000, speed));
    if (!set)
      say(describe(set.error())); // the fan goes on as it did
    co_await vtr::io::pause_until(time, time.now() + vtr::time::seconds(1), stop);
  }
}
// guide: end
