// Says what is on each NVMe drive of a PC, without an operating system.
#include "disk_report.hpp"

#include <array>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/nvme/nvme.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/x86_64/x86_64.hpp>

int report_drives(vtr::x86_64::pci_config_access config, const vtr::pci::host_bridge& bridge,
                  void (*print)(const char*, ...));

// guide: drive
namespace hw = vtr::x86_64; // the processor's side of an image
namespace nvme = vtr::nvme;
using pci_device = vtr::pci::device<hw::pci_config_access>;

// One drive of the machine, and all that its driver works with.
struct pc_drive {
  using registers_type = nvme::pci_registers<hw::pci_config_access>;
  using driver = nvme::device<registers_type, hw::identity_dma>;

  registers_type registers;
  hw::identity_dma dma; // the drive sees memory as the processor does
  alignas(4096) std::array<std::byte, driver::memory_needed> memory{};
  driver disk; // the last member, so that it stops the drive before the others go

  bool start(pci_device& device, const vtr::pci::host_bridge& bridge) {
    return registers.probe(device, bridge, hw::uncached_mmio{}) &&
           disk.init(registers, dma, memory).has_value();
  }
};
// guide: end

namespace {

// guide: drives
struct no_sleep { // the loop asks the drive again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> look(pc_drive& drive, void (*print)(const char*, ...)) {
  alignas(4) static std::array<std::byte, 4096> storage; // the drive writes here
  if (drive.disk.geometry().block_size > storage.size())
    co_return;
  try {
    co_await report(drive.disk, vtr::lease::borrow(storage), print);
  } catch (const vtr::failure& failed) {
    print("the drive fails: %s\n", failed.what());
  }
}
} // namespace

// Returns how many drives there are. `bridge` tells where the processor sees their registers.
int report_drives(hw::pci_config_access config, const vtr::pci::host_bridge& bridge,
                  void (*print)(const char*, ...)) {
  static pc_drive drive; // 40 KB: too large for most stacks
  static hw::tsc_clock clock;
  static vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  int found = 0;
  vtr::pci::enumerate(config, [&](pci_device& device) {
    if (!pc_drive::registers_type::is_nvme(device))
      return;
    ++found;
    if (!drive.start(device, bridge)) {
      print("a drive that does not start\n");
      return;
    }
    no_sleep idle;
    vtr::exec::run(loop, look(drive, print), idle, drive.disk);
    drive.disk.shutdown(); // before `drive` takes the next one
  });
  return found;
}
// guide: end
