// The board's side of i2s_tone.hpp: a Raspberry Pi 3 without an operating system, with an
// amplifier such as the MAX98357A on its header: BCLK on pin 12 (GPIO 18), LRC on 35 (GPIO 19)
// and DIN on 40 (GPIO 21). A start-up of your own calls it, with the memory from 0x3f00'0000
// on mapped as device memory. Compiled by a test and run by none: QEMU has no I2S for this
// board.
#include "i2s_tone.hpp"

#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pcm.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/run.hpp>

// guide: board
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// Plays until something fails, and says what did.
void tone_on_pi(void (*say)(const char*)) try {
  static std::byte memory[sound_bytes]; // the controller below reads it
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  for (const std::uint32_t pin : {18u, 19u, 21u})
    if (!pins.select(vtr::gpio::dynamic_index{pin}, pi::gpio_function::alt0))
      return say("a pin of the amplifier cannot be used");

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::cprman<registers> clocks(registers(0x3f10'1000), 19'200'000); // the crystal
  pi::pcm_controller controller(registers(0x3f20'3000), clocks, clock);
  auto port = controller.open(sound_form);
  if (!port)
    return say(describe(port.error()));

  int gaps = 0;
  say(describe(vtr::exec::run(play_a440(*port, memory, gaps), controller)));
} catch (const vtr::failure&) {
  say("the sound's clock did not start: does something else use it?");
}
// guide: end
