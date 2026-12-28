// The board's side of pwm_cooler.hpp: a Raspberry Pi 3 without an operating system. GPIO 18,
// pin 12 of the header, drives a transistor that pulls the fan's control wire low. The
// thermometer, a TMP117, is on pins 3 and 5 (GPIO 2 and 3). A start-up of your own calls it,
// with the memory from 0x3f00'0000 on mapped as device memory. Compiled by a test and run by
// none: QEMU has no PWM.
#include "pwm_cooler.hpp"

#include <vtr/bcm2835/bsc.hpp>
#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/pwm.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/pwm/inverted.hpp>

// guide: board
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// Returns only when a part did not start, and has said which. The fan then turns at full speed.
void cooler_on_pi(void (*say)(const char*)) try {
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));

  vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them
  // 400 MHz is the most that this chip's core runs at. If it is slower, so is the bus.
  pi::bsc bus(registers(0x3f80'4000), clock,
              {.core_hz = 400'000'000, .restart_may_become_stop_start = true}); // a TMP117 may
  auto thermometer = vtr::i2c::chip_at(bus, buffers, 0x48, 100'000);
  if (!thermometer || !pi::route(pins, pi::pin_groups::bsc1))
    return say("the thermometer's bus did not start");

  pi::cprman<registers> clocks(registers(0x3f10'1000), 19'200'000); // the crystal
  pi::pwm_block timer(registers(0x3f20'c000), clocks, clock);
  auto fan = vtr::pwm::attach_inverted(timer, 0); // the transistor turns the signal round
  if (!fan || !pins.select(vtr::gpio::static_index<18>{}, pi::gpio_function::alt5))
    return say("the fan's timer has no such output");

  vtr::exec::run(time, cool(time, *thermometer, *fan, say), bus, timer);
} catch (const vtr::failure&) {
  say("the fan's timer did not start: does something else use it?");
}
// guide: end
