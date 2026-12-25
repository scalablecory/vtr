// What is plugged into the USB sockets of a PC, whose firmware has given the PCI devices their
// addresses.
#include "xhci_board.hpp"

#include <vtr/exec/interrupt.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/x86_64/x86_64.hpp>

// guide: pc
namespace hw = vtr::x86_64; // the processor's side of an image
using pc_type = vtr::pci::host<hw::pci_config_access, hw::uncached_mmio, hw::identity_dma>;

// `line` is the message that the controller sends to wake the processor.
bool show_usb(pc_type& pc, vtr::exec::executor& time, hw::idle_source& idle,
              vtr::exec::interrupt_source& interrupts, vtr::machine::msi_message line,
              void (*show)(const plugged_in&)) {
  return show_on(pc, time, {.interrupt = line}, show, idle, interrupts);
}
// guide: end
