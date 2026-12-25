// The start counter in a virtual machine without an operating system, on its real disk.
#include "machine.hpp"
#include "start_counter.hpp"

#include <array>
#include <cstddef>
#include <utility>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/virtio/pci_transport.hpp>
#include <vtr/virtio/timed_disk.hpp>

// guide: disk
namespace virtio = vtr::virtio;

// One disk of the machine, and all that its driver works with.
struct vm_disk {
  using driver = virtio::timed_disk<virtio::pci_transport, hw::identity_dma, vtr::exec::executor>;

  virtio::pci_transport registers;
  hw::identity_dma dma; // how the device sees memory
  alignas(64) std::array<std::byte, driver::memory_needed(128)> rings{};
  driver disk; // the last member, so that it stops the device before the others go

  explicit vm_disk(vtr::exec::executor& time) : disk(time) {}

  // `interrupt` is what the device sends when it has an answer.
  bool start(pci_device& device, const vm_machine& m, vtr::machine::msi_message interrupt) {
    return registers.probe(device, m.bridge, hw::uncached_mmio{}) &&
           registers.set_msix(0, interrupt) &&
           disk.init(registers, dma, rings, {.vector = 0}).has_value();
  }
};
// guide: end

// guide: count
vtr::task<void> count_on(vm_disk& vm, vtr::lease buffer, unsigned& starts) {
  try {
    starts = co_await count_start(vm.disk, std::move(buffer));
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
    vm_disk vm(m.loop);
    if (vm.start(device, m, interrupt))
      vtr::exec::run(m.loop, count_on(vm, vtr::lease::borrow(storage), starts), m.idle,
                     m.interrupts, vm.disk);
  });
  return starts;
}
// guide: end
