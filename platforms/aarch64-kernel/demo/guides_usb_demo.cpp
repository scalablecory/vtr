// The Raspberry Pi 3 code of dwc2's usage guide, booted on QEMU's raspi3b:
// hal/dwc2/examples/dwc2_pi.cpp itself is linked into this image (CMakeLists.txt), and lists what
// is plugged into the hub. QEMU's hub is full speed, so no split transaction runs.
#include "guides_board.hpp"

#include <vtr/raspberry_pi/board.hpp>

bool list_usb_of_pi(vtr::exec::executor& time, vtr::aarch64::idle_source& idle,
                    interrupt_source& interrupts);

int vtr::platform::app_main() noexcept {
  if (!map_mmio(phys_addr{0x3f00'0000}, 0x100'0000))
    return 1;
  guide_board on;
  if (!on.bind("brcm,bcm2708-usb", raspberry_pi::usb_interrupt, 0) ||
      !list_usb_of_pi(on.time, on.idle, on.interrupts))
    return 1;
  print("guides usb demo ok\n");
  return 0;
}
