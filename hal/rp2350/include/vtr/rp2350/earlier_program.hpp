// For a start-up: ends what an earlier program left running. A debugger that starts a program anew
// asserts SYSRESETREQ, and that "resets only the core on which SYSRESETREQ is asserted, and not the
// wider system" (RP2350 datasheet, 3.7.5, AIRCR). So DMA goes on writing into memory that is now
// another program's, the second core runs on, interrupts stay enabled in the blocks, a watchdog
// counts on, and clocks that were switched off for the sleep stay so.
//
// The pins need it after a watchdog's reset too. A reset of PADS_BANK0 isolates each pad, which
// then keeps what it was given last (9.3, 9.7): an output that was high is high until software
// opens the pad. It opens here, to the level that the new program wants.
//
// After power-on it changes nothing that a program sees, but for those levels.
#pragma once

#include <bit>
#include <cstdint>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/watchdog.hpp>

namespace vtr::rp2350 {

// The blocks that stay out of their reset: the pins of the flash that the program runs from, the
// PLLs that its clocks may come from (clocks::start stops them in its order), and what a debugger
// may be using. All others of 7.5's list are held.
inline constexpr std::uint32_t blocks_in_use =
    reset_bit(block_reset::io_qspi) | reset_bit(block_reset::pads_qspi) |
    reset_bit(block_reset::pll_sys) | reset_bit(block_reset::pll_usb) |
    reset_bit(block_reset::syscfg) | reset_bit(block_reset::jtag);
inline constexpr std::uint32_t blocks_to_hold =
    ((reset_bit(block_reset::usbctrl) << 1) - 1) & ~blocks_in_use;

// Outputs of GPIO 0 to 31, and those of them that are high: a bit per pin.
struct pin_levels {
  std::uint32_t pins = 0, high = 0;
};
// Makes each of them an output of the program's at its level, whatever drove the pin before. A
// pin that has the level already does not move.
template <regs::bus B>
void drive(gpio<B>& pins, pin_levels levels) noexcept {
  for (std::uint32_t left = levels.pins; left != 0; left &= left - 1) {
    const auto pin = static_cast<unsigned>(std::countr_zero(left));
    (void)pins.output(pin, ((levels.high >> pin) & 1u) != 0); // a pin that is there
  }
}

// The registers that end_earlier_program needs (`base`).
template <regs::bus B>
struct earlier_blocks {
  B resets, psm, watchdog, powman, clocks;
  typename gpio<B>::buses pins;
};

// Core 1 goes back to where it waits after a reset, the watchdog stops, no clock is switched off or
// kept from its source any more, and every block but `blocks_in_use` is in its reset, where it
// stays until a driver's composition releases it. The pins of `levels` are driven to them, and go
// on so while their blocks are held; every other pin of bank 0 is as after power-on (no output,
// pulled down).
//
// Call it before the program's variables have their first values: it uses none, and until it has
// run a DMA channel may overwrite them. It cannot fail: when core 1 does not stop within a bound,
// it goes on.
//
// It leaves alone the flash's interface and its cache, the oscillators, the always-on domain, and
// the access rules (ACCESSCTRL). What selects and divides a clock is clocks::start's.
template <regs::bus B>
void end_earlier_program(earlier_blocks<B> chip, pin_levels levels = {}) noexcept {
  constexpr std::uint32_t io_bit = reset_bit(block_reset::io_bank0),
                          pads_bit = reset_bit(block_reset::pads_bank0);
  resets<B> blocks(chip.resets);
  for (const std::uint32_t gates : {clocks_regs::wake_en0, clocks_regs::wake_en1,
                                    clocks_regs::sleep_en0, clocks_regs::sleep_en1})
    chip.clocks.template write<std::uint32_t>(gates, ~std::uint32_t{0});
  for (const std::uint32_t rescue : {clocks_regs::resus_clear, std::uint32_t{0}})
    chip.clocks.template write<std::uint32_t>(clocks_regs::resus_ctrl, rescue);
  set_bits<psm_regs::frce_off>(chip.psm, psm_regs::proc1);
  for (unsigned polls = max_polls; polls != 0; --polls)
    if ((chip.psm.template read<std::uint32_t>(psm_regs::done::offset) & psm_regs::proc1) == 0)
      break;
  // IO_BANK0 goes into its reset first, and with it every pin's function. Then each pad is
  // opened to what the pin is from now on, and only then closed by their own reset, which keeps
  // that.
  blocks.hold(blocks_to_hold & ~pads_bit);
  chip.pins.sio.template write<std::uint32_t>(gpio_regs::sio_oe_clr, ~std::uint32_t{0});
  chip.pins.sio.template write<std::uint32_t>(gpio_regs::sio_hi_oe_clr, ~std::uint32_t{0});
  if (blocks.release(io_bit | pads_bit)) {
    gpio<B> pins(chip.pins);
    drive(pins, levels);
    for (unsigned pin = 0; pin < gpio_count; ++pin)
      if (pin >= 32 || ((levels.pins >> pin) & 1u) == 0)
        chip.pins.pads.template write<std::uint32_t>(gpio_regs::pad(pin), gpio_regs::pad_pde);
  }
  blocks.hold(pads_bit);
  blocks.hold(io_bit);
  clear_bits<watchdog_regs::ctrl>(chip.watchdog, watchdog_regs::ctrl_enable);
  // Else the next watchdog's reset might begin another program than this one (5.2.4).
  chip.watchdog.template write<std::uint32_t>(watchdog_regs::scratch4, 0);
  chip.powman.template write<std::uint32_t>(watchdog_regs::powman_boot0, 0);
  // Nothing of the earlier program is left for core 1 to find.
  clear_bits<psm_regs::frce_off>(chip.psm, psm_regs::proc1);
}

} // namespace vtr::rp2350
