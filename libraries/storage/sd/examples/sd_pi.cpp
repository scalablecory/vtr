// The board's side of card_facts.hpp: the card slot of a Raspberry Pi 3 without an operating
// system. A start-up of your own calls it, with the memory from 0x3f00'0000 on mapped as
// device memory.
#include "card_facts.hpp"

#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sd/high_speed.hpp>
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
bool show_card_on_pi(std::uint32_t clock_hz, int (*print)(const char*, ...)) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::card_sdhci))
    return false;
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  vtr::sdhci::host<vtr::sdhci::bcm2835_emmc<registers>> slot; // the Pi's needs its name
  if (!slot.init(registers(0x3f30'0000), vtr::time::clock_ref(clock),
                 {.base_clock_hz = clock_hz, .card_detect_broken = true}))
    return false;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::sd::high_speed_card card(slot, loop);
  never_idle idle;
  vtr::exec::run(loop, card_facts::show(card, print), idle, slot);
  return true;
}
// guide: end
