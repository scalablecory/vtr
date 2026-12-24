// The guide's two programs for a virtual machine, one after the other: a disk's starts are counted
// twice, and the first network card gets an address. An image's start-up code passes the parts of
// the machine one by one, as platforms/x86_64-uefi/demo/guides_virtio_demo.cpp does.
#include "machine.hpp"

#include <vtr/io/address.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/virtio/pci_transport.hpp>

unsigned count_start_of(vm_machine& m, vtr::machine::msi_message interrupt); // virtio_disk.cpp
bool run_on(pci_device& device, vm_machine& m, vtr::machine::msi_message interrupt,
            vtr::random::key stack_secret, vtr::random::key dhcp_secret,
            void (*tell)(vtr::io::ipv4_address)); // virtio_network.cpp

// False when there is no network card, or it does not start. Declared again in the demo named
// above: change both.
bool run_guide(hw::pci_config_access& config, const vtr::pci::host_bridge& bridge,
               vtr::exec::executor& loop, vtr::exec::interrupt_source& interrupts,
               hw::idle_source& idle, hw::tsc_clock& clock, vtr::machine::msi_message disk_line,
               vtr::machine::msi_message card_line, vtr::random::key stack_secret,
               vtr::random::key dhcp_secret, void (*counted)(unsigned starts),
               void (*tell)(vtr::io::ipv4_address)) {
  namespace virtio = vtr::virtio;
  vm_machine here{config, bridge, loop, interrupts, idle, clock};
  for (int start = 0; start < 2; ++start)
    counted(count_start_of(here, disk_line));

  bool found = false, ran = false;
  vtr::pci::enumerate(config, [&](pci_device& device) {
    const bool is_card = device.vendor() == virtio::pci_vendor &&
                         (device.device_id() == virtio::pci_device_net_modern ||
                          device.device_id() == virtio::pci_device_net_transitional);
    if (is_card && !found) {
      found = true;
      ran = run_on(device, here, card_line, stack_secret, dhcp_secret, tell);
    }
  });
  return ran;
}
