// The PCI devices in an image without an operating system, through the window (ECAM) in which
// each function's registers are ordinary memory.
#include <cstdint>
#include <optional>
#include <vtr/pci/pci.hpp>

// guide: image
namespace pci = vtr::pci;

// The network card, if there is one. `window` is where the image mapped the registers of bus 0
// and of the buses after it, as device memory.
std::optional<pci::address> find_network_card(volatile std::uint32_t* window, unsigned buses) {
  pci::ecam_access access{window, buses};
  std::optional<pci::address> card;
  pci::enumerate(access, [&](pci::device<pci::ecam_access>& device) {
    if (!card && device.is(pci::kind::network))
      card = device.addr();
  });
  return card;
}
// guide: end
