// The same on a PC, whose firmware has given the PCI devices their addresses.
#include "xhci_board.hpp"

#include <cstdint>
#include <optional>
#include <vtr/pci/pci.hpp>
#include <vtr/x86_64/x86_64.hpp>

std::optional<vtr::pci::bar> find_usb(vtr::x86_64::pci_config_access config);
bool show_usb(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&));

// guide: pc
namespace pci = vtr::pci;

// Turns the first USB controller on and returns where the firmware has put its registers.
std::optional<pci::bar> find_usb(vtr::x86_64::pci_config_access config) {
  std::optional<pci::bar> found;
  pci::enumerate(config, [&found](auto& device) {
    if (found || device.class_code() != 0x0c || device.subclass() != 0x03 ||
        device.read8(pci::reg::revision + 1) != 0x30) // serial bus, USB, xHCI
      return;
    const pci::bar registers = device.read_bar(0);
    if (!registers.present() || registers.base.value == 0)
      return; // the firmware has left it out
    device.set_command(pci::cmd::memory | pci::cmd::bus_master);
    found = registers;
  });
  return found;
}

bool show_usb(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&)) {
  return show_on<vtr::x86_64::identity_dma, vtr::x86_64::tsc_clock>(registers, size, show);
}
// guide: end
