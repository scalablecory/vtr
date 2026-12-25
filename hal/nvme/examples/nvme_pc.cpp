// Says what is on each NVMe drive of a PC, without an operating system. The processor sleeps while
// a drive works.
#include "look_at_drives.hpp"

#include <vtr/exec/run.hpp>
#include <vtr/nvme/drive.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/x86_64/x86_64.hpp>

// guide: pc
namespace hw = vtr::x86_64; // the processor's side of an image
using pc_type = vtr::pci::host<hw::pci_config_access, hw::uncached_mmio, hw::identity_dma>;

// Returns how many drives there are.
int report_drives(pc_type& pc, vtr::exec::executor& time, hw::idle_source& idle,
                  vtr::exec::interrupt_source& interrupts, vtr::machine::msi_message line,
                  void (*print)(const char*, ...)) {
  vtr::nvme::drive drive(pc, time);
  return vtr::exec::run(time, look(pc, drive, line, print), idle, interrupts, drive);
}
// guide: end
