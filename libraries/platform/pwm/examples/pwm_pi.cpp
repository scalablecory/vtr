// A fan on a Raspberry Pi 3 without an operating system. GPIO 18, pin 12 of the header, drives
// a transistor that pulls the fan's control wire low. A start-up of your own calls it, with
// the memory from 0x3f00'0000 on mapped as device memory. Compiled by a test and run by none:
// QEMU has no PWM.
#include <algorithm>
#include <optional>
#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pwm.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/coro/detached.hpp>

// guide: board
namespace pi = vtr::bcm2835;
namespace pwm = vtr::pwm;
using registers = vtr::regs::mmio_bus<>;

vtr::task<void> hold(pwm::channel auto& fan, pwm::waveform wanted,
                     std::optional<pwm::result<pwm::waveform>>& out_got) {
  out_got = co_await fan.apply(wanted);
}

// Follows `wanted`, a speed in percent, for ever. False when the board does not start.
bool fan_on_pi(unsigned (*wanted)()) try {
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::cprman<registers> clocks(registers(0x3f10'1000), 19'200'000); // the crystal
  pi::pwm_block timer(registers(0x3f20'c000), clocks, clock);
  auto fan = timer.attach(0);

  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!fan || !pins.select(vtr::gpio::static_index<18>{}, pi::gpio_function::alt5))
    return false;
  while (true) {
    const pwm::waveform speed{.period_ns = 40'000,
                              .duty_ns = 400 * std::min(wanted(), 100u),
                              .polarity = pwm::polarity::inverted, // the transistor turns it back
                              .enabled = true};
    std::optional<pwm::result<pwm::waveform>> got; // empty until it is in effect or has failed
    if (!vtr::start_detached(hold(*fan, speed, got)))
      return false; // no memory for the task
    while (!got.has_value())
      timer.poll();
  }
} catch (const vtr::failure&) { // the PWM clock did not start, or something else uses it
  return false;
}
// guide: end
