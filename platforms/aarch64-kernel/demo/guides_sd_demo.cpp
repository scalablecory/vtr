// The Raspberry Pi 3 code of sdhci's usage guide, booted on QEMU's raspi3b:
// hal/sdhci/examples/sdhci_pi.cpp itself is linked into this image (CMakeLists.txt), and says which
// card is in the slot. It writes nothing on it.
#include <cstdint>
#include <vtr/platform/platform.hpp>

bool card_in_pi(std::uint32_t clock_hz);

int vtr::platform::app_main() noexcept {
  if (!map_mmio(phys_addr{0x3f00'0000}, 0x100'0000))
    return 1;
  std::uint32_t clock_hz = 0;
  tree().each_compatible("brcm,bcm2835-sdhci", [&](const devicetree::node& node) {
    clock_hz = static_cast<std::uint32_t>(tree().clock_rate(node, 0).value_or(0));
    return false;
  });
  if (!card_in_pi(clock_hz))
    return 1;
  print("guides sd demo ok\n");
  return 0;
}
