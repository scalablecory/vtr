// The machine's PCI as one object, for the drivers that start with one call (pci::host). A header
// of its own: only an image that includes it compiles any of it.
#pragma once

#include <vtr/pci/host.hpp>
#include <vtr/platform/platform.hpp>

namespace vtr::platform {

using pci_machine = pci::host<pci::ecam_access, mmio, identity_dma>;
// Linked with src/pci.cpp, and the first call is the boot core's, before start_cores. No firmware
// has given the devices addresses: call pci::assign (with pci_resources()) before a driver starts.
// On a machine whose devices do not see memory as the processor does (pci_dma() is nothing) a
// device is found and cannot be opened: every start says that its registers are out of reach.
inline pci_machine pci_devices() noexcept {
  static constexpr pci::host_bridge none{};
  return {pci_config(), pci_dma() ? pci_bridge() : none, mmio{}, identity_dma{}};
}

} // namespace vtr::platform
