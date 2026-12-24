// The start counter in a virtual machine without an operating system, on its real disk.
#include "disk_guard.hpp"
#include "machine.hpp"

#include <array>
#include <vtr/exec/event_loop.hpp>
#include <vtr/virtio/blk.hpp>
#include <vtr/virtio/pci_transport.hpp>

// guide: disk
namespace virtio = vtr::virtio;

// One disk of the machine, and all that its driver works with.
struct vm_disk {
  using driver = virtio::blk_device<virtio::pci_transport, hw::identity_dma>;

  virtio::pci_transport registers;
  hw::identity_dma dma; // how the device sees memory
  alignas(64) std::array<std::byte, driver::memory_needed(128)> rings{};
  driver disk; // the last member, so that it stops the device before the others go

  // `interrupt` is what the device sends when it has an answer.
  bool start(pci_device& device, const vm_machine& m, vtr::machine::msi_message interrupt) {
    return registers.probe(device, m.bridge, hw::uncached_mmio{}) &&
           registers.set_msix(0, interrupt) &&
           disk.init(registers, dma, rings, {.vector = 0}).has_value();
  }
};
// guide: end

// guide: count
vtr::task<void> count_on(vm_disk& vm, vtr::exec::executor& loop, vtr::lease buffer,
                         unsigned& starts) {
  try {
    co_await careful_count(vm.disk, loop, std::move(buffer), starts); // 30 seconds at most
  } catch (const vtr::failure&) {
    // This disk is broken, or does not answer. There may be another.
  }
}

// The number of this start, from the first disk that says "starts: ". 0 when there is none, or
// when it fails.
unsigned count_start_of(vm_machine& m, vtr::machine::msi_message interrupt) {
  static std::array<std::byte, 4096> storage;
  unsigned starts = 0;
  vtr::pci::enumerate(m.config, [&](pci_device& device) {
    const bool is_disk = device.vendor() == virtio::pci_vendor &&
                         (device.device_id() == virtio::pci_device_blk_modern ||
                          device.device_id() == virtio::pci_device_blk_transitional);
    if (!is_disk || starts != 0)
      return;
    vm_disk vm;
    if (vm.start(device, m, interrupt))
      vtr::exec::run(m.loop, count_on(vm, m.loop, vtr::lease::borrow(storage), starts), m.idle,
                     m.interrupts, vm.disk);
  });
  return starts;
}
// guide: end
