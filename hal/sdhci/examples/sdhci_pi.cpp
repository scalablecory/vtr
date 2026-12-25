// Which card is in the slot of a Raspberry Pi 3, without an operating system? A start-up of your
// own calls it, with the memory from 0x3f00'0000 on mapped as device memory.
#include "card_report.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/sdhci/sdhci.hpp>

// guide: pi
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;
using slot_type = vtr::sdhci::host<vtr::sdhci::bcm2835_emmc<registers>>;

struct no_sleep { // the loop asks the slot again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> look(slot_type& slot, vtr::exec::executor& loop, bool& good) {
  vtr::sd::card card(slot, loop);
  good = co_await report(card, &vtr::aarch64::print);
}

// `clock_hz` is the clock that drives the controller. The Pi's firmware knows it.
bool card_in_pi(std::uint32_t clock_hz) {
  // The slot's six wires go to one of the chip's two controllers.
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::card_sdhci))
    return false;

  static vtr::aarch64::counter_clock clock;
  static vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  slot_type slot;
  if (!slot.init(registers(0x3f30'0000), vtr::time::clock_ref(clock),
                 {.base_clock_hz = clock_hz, .card_detect_broken = true}))
    return false;
  no_sleep idle;
  bool good = false;
  vtr::exec::run(loop, look(slot, loop, good), idle, slot);
  return good;
}
// guide: end
