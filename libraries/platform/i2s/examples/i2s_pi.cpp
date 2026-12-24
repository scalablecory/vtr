// The board's side of i2s_tone.hpp: a Raspberry Pi 3 without an operating system, with an
// amplifier such as the MAX98357A on its header: BCLK on pin 12 (GPIO 18), LRC on 35 (GPIO 19)
// and DIN on 40 (GPIO 21). A start-up of your own calls it, with the memory from 0x3f00'0000
// on mapped as device memory. Compiled by a test and run by none: QEMU has no I2S for this
// board.
#include "i2s_tone.hpp"

#include <array>
#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pcm.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/coro/detached.hpp>

// guide: board
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// Plays until something fails, and returns what did.
vtr::i2s::error tone_on_pi() try {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  for (const std::uint32_t pin : {18u, 19u, 21u})
    if (!pins.select(vtr::gpio::dynamic_index{pin}, pi::gpio_function::alt0))
      return vtr::i2s::error::fault;

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::cprman<registers> clocks(registers(0x3f10'1000), 19'200'000); // the crystal
  pi::pcm_controller controller(registers(0x3f20'3000), clocks, clock);
  auto port = controller.open({.frame_rate = 48'000, .channels = 2, .sample_bits = 16});
  if (!port)
    return port.error();

  tone a440(440, port->frame_rate());
  static std::array<std::byte, 480 * 4> one, two; // 10 ms each
  auto end_one = vtr::i2s::error::fault, end_two = end_one;
  if (!vtr::start_detached(play(*port, a440, one, end_one)) ||
      !vtr::start_detached(play(*port, a440, two, end_two)))
    port->stop(); // no memory for a task
  while (controller.in_flight() != 0)
    controller.poll(); // again within controller.service_slack(), or there is a gap
  return end_one == vtr::i2s::error::stopped ? end_two : end_one;
} catch (const vtr::failure&) { // something else uses the clock
  return vtr::i2s::error::in_use;
}
// guide: end
