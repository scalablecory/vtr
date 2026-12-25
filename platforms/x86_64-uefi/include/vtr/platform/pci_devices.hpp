// The machine's PCI as one object, for the drivers that start with one call (pci::host). A header
// of its own: only an image that includes it compiles any of it.
#pragma once

#include <vtr/pci/host.hpp>
#include <vtr/platform/platform.hpp>

namespace vtr::platform {

using pci_machine = pci::host<config_access, mmio, identity_dma>;
// The first call is the boot core's, before start_cores (pci_config).
inline pci_machine pci_devices() noexcept {
  return {pci_config(), pci_bridge(), mmio{}, identity_dma{}};
}

} // namespace vtr::platform
