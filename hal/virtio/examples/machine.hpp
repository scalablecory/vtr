// What the start-up code of an image has ready before its drivers start.
#pragma once

#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/x86_64/x86_64.hpp>

// guide: machine
namespace hw = vtr::x86_64; // the processor's side of an image

struct vm_machine {
  hw::pci_config_access& config;           // the way to the PCI devices' settings
  const vtr::pci::host_bridge& bridge;     // where the processor sees their registers
  vtr::exec::executor& loop;               // runs the tasks
  vtr::exec::interrupt_source& interrupts; // brings the devices' interrupts to them
  hw::idle_source& idle;                   // sleeps until an interrupt
  hw::tsc_clock& clock;
};
using pci_device = vtr::pci::device<hw::pci_config_access>;
// guide: end
