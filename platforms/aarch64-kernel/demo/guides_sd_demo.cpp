// The Raspberry Pi 3 code of sdhci's usage guide, booted on QEMU's raspi3b:
// hal/sdhci/examples/sdhci_pi.cpp itself is linked into this image (CMakeLists.txt), and says which
// card is in the slot. It writes nothing on it.
#include "guides_board.hpp"

#include <vtr/raspberry_pi/board.hpp>

bool card_in_pi(vtr::exec::executor& time, vtr::aarch64::idle_source& idle,
                interrupt_source& interrupts);

int vtr::platform::app_main() noexcept {
  if (!map_mmio(phys_addr{0x3f00'0000}, 0x100'0000))
    return 1;
  guide_board on;
  if (!on.bind("brcm,bcm2835-sdhci", raspberry_pi::card_interrupt, 0) ||
      !card_in_pi(on.time, on.idle, on.interrupts))
    return 1;
  print("guides sd demo ok\n");
  return 0;
}
