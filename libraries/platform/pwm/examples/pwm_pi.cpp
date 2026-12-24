// A fan on a Raspberry Pi 3 without an operating system. GPIO 18, pin 12 of the header, drives
// a transistor that pulls the fan's control wire low. A start-up of your own calls it, with
// the memory from 0x3f00'0000 on mapped as device memory. Compiled by a test and run by none:
// QEMU has no PWM.
#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pwm.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pwm/say.hpp>

// guide: board
namespace pi = vtr::bcm2835;
namespace pwm = vtr::pwm;
using registers = vtr::regs::mmio_bus<>;

// Follows `wanted`, a part from 0 to 1, until the timer does not take it.
vtr::task<pwm::error> follow(pwm::channel auto& fan, double (*wanted)()) {
  for (;;) {
    pwm::waveform speed = pwm::duty(25'000, wanted());
    speed.polarity = pwm::polarity::inverted; // the transistor turns it back
    if (const auto got = co_await fan.apply(speed); !got)
      co_return got.error();
  }
}

// Returns only when it cannot go on, with the reason.
pwm::error fan_on_pi(double (*wanted)()) try {
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::cprman<registers> clocks(registers(0x3f10'1000), 19'200'000); // the crystal
  pi::pwm_block timer(registers(0x3f20'c000), clocks, clock);
  auto fan = timer.attach(0);
  if (!fan)
    return fan.error();

  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pins.select(vtr::gpio::static_index<18>{}, pi::gpio_function::alt5))
    return pwm::error::unsupported;
  return vtr::exec::run(follow(*fan, wanted), timer);
} catch (const vtr::failure&) { // the PWM clock did not start, or something else uses it
  return pwm::error::fault;
}
// guide: end
