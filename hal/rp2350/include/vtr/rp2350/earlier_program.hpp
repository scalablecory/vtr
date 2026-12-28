// For a start-up: ends what an earlier program left running. A debugger that starts a program anew
// asserts SYSRESETREQ, and that "resets only the core on which SYSRESETREQ is asserted, and not the
// wider system" (RP2350 datasheet, 3.7.5, AIRCR). So DMA goes on writing into memory that is now
// another program's, the second core runs on, interrupts stay enabled in the blocks, and a
// watchdog counts on.
//
// The pins need it after a watchdog's reset too. A reset of PADS_BANK0 isolates each pad, which
// then keeps what it was given last (9.3, 9.7): an output that was high is high until software
// opens the pad.
//
// After power-on it changes nothing that a program sees.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>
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

// Core 1 goes back to where it waits after a reset, the watchdog stops, every pin of bank 0 is as
// after power-on (no output, pulled down), and every block but `blocks_in_use` is in its reset,
// where it stays until a driver's composition releases it.
//
// Call it before the program's variables have their first values: it uses none, and until it has
// run a DMA channel may overwrite them. It cannot fail: when core 1 does not stop within a bound,
// it goes on.
//
// It leaves alone what is not in RESETS: the clocks, the flash's interface and its cache, the
// always-on domain, and the access rules (ACCESSCTRL).
template <regs::bus B>
void end_earlier_program(B resets_block, B psm, B watchdog_block, B sio, B pads) noexcept {
  constexpr std::uint32_t pads_bit = reset_bit(block_reset::pads_bank0);
  resets<B> blocks(resets_block);
  set_bits<psm_regs::frce_off>(psm, psm_regs::proc1);
  for (unsigned polls = max_polls; polls != 0; --polls)
    if ((psm.template read<std::uint32_t>(psm_regs::done::offset) & psm_regs::proc1) == 0)
      break;
  // IO_BANK0 goes into its reset first, and with it every pin's function. Then the pads are
  // opened, so that they take that over, and only then closed by their own reset.
  blocks.hold(blocks_to_hold & ~pads_bit);
  sio.template write<std::uint32_t>(gpio_regs::sio_oe_clr, ~std::uint32_t{0});
  sio.template write<std::uint32_t>(gpio_regs::sio_hi_oe_clr, ~std::uint32_t{0});
  if (blocks.release(pads_bit))
    for (unsigned pin = 0; pin < gpio_count; ++pin)
      pads.template write<std::uint32_t>(gpio_regs::pad(pin), gpio_regs::pad_pde);
  blocks.hold(pads_bit);
  clear_bits<watchdog_regs::ctrl>(watchdog_block, watchdog_regs::ctrl_enable);
  // Nothing of the earlier program is left for core 1 to find.
  clear_bits<psm_regs::frce_off>(psm, psm_regs::proc1);
}

} // namespace vtr::rp2350
