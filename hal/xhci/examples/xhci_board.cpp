// The board's side of xhci_ports.hpp: an xHCI controller on PCI Express, on a 64-bit Arm
// machine without an operating system.
#include "xhci_board.hpp"

#include <cstdint>
#include <optional>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/pci/topology.hpp>

std::optional<vtr::pci::resource> find_usb(vtr::pci::ecam_access config,
                                           const vtr::pci::resources& free);
bool show_usb(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&));

// guide: find
namespace pci = vtr::pci;

// Gives the PCI devices their addresses and turns the USB controller on. Returns where its
// registers are on the bus. `free` is the memory that the board has for devices.
std::optional<pci::resource> find_usb(pci::ecam_access config, const pci::resources& free) {
  static pci::topology<32> found;
  pci::assign(config, free, found);
  for (const pci::node& node : found) {
    if (node.class_code != 0x0c0330 || !node.complete()) // serial bus, USB, xHCI
      continue;
    pci::device(config, node.addr).set_command(pci::cmd::memory | pci::cmd::bus_master);
    return node.bar[0];
  }
  return std::nullopt;
}
// guide: end

// guide: show
bool show_usb(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&)) {
  return show_on<vtr::aarch64::identity_dma, vtr::aarch64::counter_clock>(registers, size, show);
}
// guide: end
