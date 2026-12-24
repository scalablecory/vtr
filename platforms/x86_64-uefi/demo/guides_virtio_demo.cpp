// The image code of virtio's usage guide, booted: the example files themselves are linked into
// this image (CMakeLists.txt), and here they get what start-up code would give them.
// - virtio_disk.cpp counts two starts on the disk that says "starts: ". The disk that the
//   machine boots from is a virtio disk too, comes first, and must be left alone.
// - virtio_network.cpp gets an address from the DHCP server of QEMU's user network.
#include "../../../hal/virtio/examples/machine.hpp"

#include <vtr/io/address.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/virtio/pci_transport.hpp>

// The guide's functions.
unsigned count_start_of(vm_machine& m, vtr::machine::msi_message interrupt);
bool run_on(pci_device& device, vm_machine& m, vtr::machine::msi_message interrupt,
            vtr::random::key stack_secret, vtr::random::key dhcp_secret,
            void (*tell)(vtr::io::ipv4_address));

namespace {

bool has_address = false;

void tell(vtr::io::ipv4_address address) {
  char text[16] = {};
  vtr::io::format(address, text);
  vtr::platform::print("my address: %s\n", text);
  has_address = !address.is_any();
}

// Whether the first network card gets an address.
bool on_the_network(vm_machine& m, vtr::machine::msi_message interrupt) {
  using namespace vtr;
  platform::entropy entropy;
  random::key stack_secret{0, 0}, dhcp_secret{0, 0};
  if (!random::make_key(entropy, stack_secret) || !random::make_key(entropy, dhcp_secret))
    return false;
  bool found = false, ran = false;
  pci::enumerate(m.config, [&](pci_device& device) {
    const bool is_card = device.vendor() == virtio::pci_vendor &&
                         (device.device_id() == virtio::pci_device_net_modern ||
                          device.device_id() == virtio::pci_device_net_transitional);
    if (is_card && !found) {
      found = true;
      ran = run_on(device, m, interrupt, stack_secret, dhcp_secret, &tell);
    }
  });
  return ran && has_address;
}

} // namespace

int vtr::platform::app_main() noexcept {
  tsc_clock clock;
  exec::executor loop{time::clock_ref(clock)};
  exec::interrupt_source interrupts(loop);
  interrupt_lines lines;
  lines.set_sink(&interrupts);
  idle_source idle;
  config_access config = pci_config();

  vm_machine here{config, pci_bridge(), loop, interrupts, idle, clock};
  for (int start = 0; start < 2; ++start)
    print("start number %u\n", count_start_of(here, lines.message_for(0)));
  if (!on_the_network(here, lines.message_for(1)))
    return 1;
  print("guides virtio demo ok\n");
  return 0;
}
