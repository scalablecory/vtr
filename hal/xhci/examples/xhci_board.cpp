// The same on a 64-bit Arm machine with PCI Express, where no firmware has given the devices
// their addresses, and without an interrupt.
#include "xhci_board.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pci/topology.hpp>

// guide: board
namespace hw = vtr::aarch64;
namespace pci = vtr::pci;
using pc_type = pci::host<pci::ecam_access, hw::device_mmio, hw::identity_dma>;

// Gives the PCI devices their addresses. `free` is the memory that the board has for devices.
void give_addresses(pci::ecam_access config, const pci::resources& free) {
  static pci::topology<32> found;
  pci::assign(config, free, found);
}

bool show_usb(pc_type& pc, vtr::exec::executor& time, hw::idle_source& idle,
              void (*show)(const plugged_in&)) {
  return show_on(pc, time, {}, show, idle); // without an interrupt it is asked 8000 times a second
}
// guide: end
