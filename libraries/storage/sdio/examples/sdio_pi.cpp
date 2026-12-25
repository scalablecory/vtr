// The board's side of io_card_facts.hpp: an SDIO card in the slot of a Raspberry Pi 3 without
// an operating system, which started from somewhere else. A start-up of your own calls it,
// with the memory from 0x3f00'0000 on mapped as device memory.
#include "io_card_facts.hpp"

#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sdhci/sdhci.hpp>

// guide: board
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// The loop asks again and again in place of sleeping.
struct never_idle {
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

// `clock_hz` is the rate of the controller's own clock, which the firmware knows.
bool show_io_card_on_pi(std::uint32_t clock_hz, int (*print)(const char*, ...)) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::card_sdhci))
    return false;
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  // bcm2835_emmc: the Pi's controller; sdio_slot: with the card's interrupt
  vtr::sdhci::host<vtr::sdhci::sdio_slot<vtr::sdhci::bcm2835_emmc<registers>>> slot;
  if (!slot.init(vtr::sdhci::bcm2835_emmc(registers(0x3f30'0000)), vtr::time::clock_ref(clock),
                 {.base_clock_hz = clock_hz, .card_detect_broken = true}))
    return false;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::sdio::bus bus(loop, slot);
  never_idle idle;
  vtr::exec::run(loop, io_card_facts::show(bus, print), idle, slot);
  return true;
}
// guide: end
