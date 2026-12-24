// The board's side of rp1_quiz.hpp, for a Raspberry Pi 5 without an operating system. It is
// compiled, and nothing here starts on a Pi 5 yet: a start-up would have to bring the PCI
// Express link up first, and give this function what it has found out.
#include "rp1_quiz.hpp"

#include <cstdint>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/rp1.hpp>

// guide: board
namespace rp1 = vtr::rp1;
using registers = rp1::mmio_window<>;

// Returns who was first, or nothing if the chip or its pins cannot be used, or are lost
// during the game. It waits until somebody presses. `map` makes physical addresses usable,
// as device memory.
const char* quiz_on_pi5(vtr::pci::ecam_access bus, const vtr::pci::host_bridge& bridge,
                        volatile void* (*map)(vtr::phys_addr, std::uint64_t)) {
  vtr::pci::device device(bus, {1, 0, 0}); // the only one behind that link
  const auto found = rp1::identify(device);
  if (!found)
    return nullptr;
  const auto windows = rp1::map_bars(*found, bridge, map);
  rp1::chip<registers> chip;
  if (!windows || !chip.start(device, *found, *windows))
    return nullptr;
  auto blocks = rp1::claim_gpio(chip);
  if (!blocks)
    return nullptr;
  rp1::gpio_bank<registers, true> pins(std::move(*blocks), rp1::bank_voltage::v3_3);
  // guide: end

  using vtr::gpio::pull;
  auto red_button = pins.take_input(5, pull::up), blue_button = pins.take_input(6, pull::up);
  auto red_lamp = pins.take_output(23, false), blue_lamp = pins.take_output(24, false);
  if (!red_button || !blue_button || !red_lamp || !blue_lamp)
    return nullptr;
  quiz::question now;
  vtr::start_detached(quiz::player("red", *red_button, *red_lamp, now));
  vtr::start_detached(quiz::player("blue", *blue_button, *blue_lamp, now));
  while (now.playing != 0) {
    pins.poll();
    if (pins.gone() != 0) // the chip is lost: end the waits, or this goes on for ever
      now.solved.request_cancel();
  }
  return now.winner;
}
