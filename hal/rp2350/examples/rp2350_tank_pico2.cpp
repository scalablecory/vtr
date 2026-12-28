// The board's side of rp2350_tank.hpp: a Raspberry Pi Pico 2, with the lights' wire on GPIO 2.
// Compiled for the chip by the build; it has not run on one.
#include "rp2350_tank.hpp"

#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/timer.hpp>

bool show_tank(int (*percent)());

// guide: board
namespace rp = vtr::rp2350;
using registers = vtr::regs::mmio_bus<>;

// Shows what `percent` says, twenty times a second. Returns false if the chip does not start.
bool show_tank(int (*percent)()) {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb), resets,
                                registers(rp::base::rosc)});
  if (!clocks.start(rp::plan_12mhz)) // the board's 12 MHz crystal; the processor gets 150 MHz
    return false;
  if (!rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::pio0)))
    return false;

  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);

  tank::pio::block<registers> block{registers(rp::base::pio0)};
  tank::strip lights(block);
  if (!lights.start(2))
    return false;
  rp::gpio<registers> pins(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  pins.configure(2, rp::function::pio0); // from here on the wire is the program's

  while (true) {
    const int now = percent();
    for (int i = 0; i < tank::lights; ++i)
      while (!lights.send(tank::light_for(now, i))) {
      }
    const auto next = timer.count() + 7'500'000; // 50 ms; the lights change in this pause
    while (timer.count() < next) {
    }
  }
}
// guide: end
