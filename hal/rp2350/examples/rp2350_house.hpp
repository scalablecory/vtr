// A small house: a thermometer that is read once a second, and a button that switches a lamp.
// rp2350_house.cpp runs this on models of the chip, rp2350_house_pico2.cpp has the lines for a
// Raspberry Pi Pico 2. Nothing here names the chip.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/core/bytes.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/gpio/button.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/io/timer.hpp>

// guide: tasks
namespace house {

// Shows the temperature, or what went wrong, once a second until `stop`. The sensor, a TMP117,
// has it in register 0, in steps of 1/128 of a degree.
vtr::task<void> watch_room(vtr::io::timer_service auto& time, vtr::i2c::chip auto& sensor,
                           void (*show)(vtr::i2c::result<double>), vtr::io::cancel_token stop) {
  for (;;) {
    const auto bytes = co_await vtr::i2c::read_register<2>(sensor, 0x00);
    if (bytes)
      show(vtr::from_be<std::int16_t>(*bytes) / 128.0);
    else
      show(std::unexpected(bytes.error()));
    const auto slept = co_await time.sleep_until(time.now() + vtr::time::seconds(1), stop);
    if (!slept)
      co_return;
  }
}

// Mirrored in libraries/platform/gpio/examples/gpio_lamp.hpp: change both.
vtr::task<vtr::gpio::error> lamp_switch(vtr::io::timer_service auto& time,
                                        vtr::gpio::edge_input auto& pin,
                                        vtr::gpio::digital_output auto& lamp,
                                        vtr::io::cancel_token stop) {
  vtr::gpio::button button(pin, time);
  for (bool on = true;; on = !on) {
    if (const auto press = co_await button.pressed(stop); !press)
      co_return press.error();
    lamp.write(on);
  }
}

// Both at once.
vtr::task<void> live(auto& time, auto& sensor, auto& button, auto& lamp,
                     void (*show)(vtr::i2c::result<double>), vtr::io::cancel_token stop = {}) {
  co_await vtr::when_all(watch_room(time, sensor, show, stop),
                         lamp_switch(time, button, lamp, stop));
}

} // namespace house
// guide: end
