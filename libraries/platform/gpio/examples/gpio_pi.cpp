// The board's side of gpio_lamp.hpp: a Raspberry Pi 3 without an operating system, with the
// button between pins 7 and 9 of its header (GPIO 4 and ground), and an LED with its resistor
// between 11 and 14 (GPIO 17 and ground). A start-up of your own calls it, with the memory
// from 0x3f00'0000 on mapped as device memory.
#include "gpio_lamp.hpp"

#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/run.hpp>

// guide: board
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// Runs until `stop` is requested, or returns why it cannot.
vtr::gpio::error lamp_on_pi(vtr::io::cancel_token stop) {
  pi::gpio_bank<registers, true> pins(registers(0x3f20'0000)); // true: with edges
  auto button = pins.take_input<4>(vtr::gpio::pull::up);
  auto lamp = pins.take_output<17>(false);
  if (!button || !lamp)
    return vtr::gpio::error::in_use;

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  for (const bool level : {true, false}) { // a pin that is shorted does not follow
    lamp->write(level);
    const auto settled = clock.now() + vtr::time::microseconds(10);
    while (clock.now() < settled)
      ;
    if (lamp->read() != level)
      return vtr::gpio::error::fault;
  }
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  return vtr::exec::run(time, lamp_switch(time, *button, *lamp, stop), pins);
}
// guide: end
