// The code of raspberry-pi's usage guide, booted on QEMU's raspi3b:
// hal/raspberry-pi/examples/raspberry_pi_desk.cpp itself is linked into this image
// (CMakeLists.txt), and says which card is in the slot, and what the test types on the keyboard.
#include "guides_board.hpp"

#include <vtr/raspberry_pi/board.hpp>

bool pi_at_desk(vtr::exec::executor& time, vtr::aarch64::idle_source& idle,
                interrupt_source& interrupts);

int vtr::platform::app_main() noexcept {
  if (!map_mmio(phys_addr{0x3f00'0000}, 0x100'0000))
    return 1;
  guide_board on;
  if (!on.bind("brcm,bcm2708-usb", raspberry_pi::usb_interrupt, 0) ||
      !on.bind("brcm,bcm2835-sdhci", raspberry_pi::card_interrupt, 1) ||
      !pi_at_desk(on.time, on.idle, on.interrupts))
    return 1;
  print("guides desk demo ok\n");
  return 0;
}
