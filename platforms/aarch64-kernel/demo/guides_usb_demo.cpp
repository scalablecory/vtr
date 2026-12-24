// The Raspberry Pi 3 code of dwc2's usage guide, booted on QEMU's raspi3b:
// hal/dwc2/examples/dwc2_pi.cpp itself is linked into this image (CMakeLists.txt), and lists what
// is plugged into the hub. QEMU's hub is full speed, so no split transaction runs.
#include <vtr/platform/platform.hpp>

bool list_usb_of_pi();

int vtr::platform::app_main() noexcept {
  if (!map_mmio(phys_addr{0x3f00'0000}, 0x100'0000) || !list_usb_of_pi())
    return 1;
  print("guides usb demo ok\n");
  return 0;
}
