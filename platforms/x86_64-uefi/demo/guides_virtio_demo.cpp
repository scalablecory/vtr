// The image code of virtio's usage guide, booted: the example files themselves are linked into
// this image (CMakeLists.txt), and here they get what start-up code would give them.
// - virtio_disk.cpp counts two starts on the disk that says "starts: ". The disk that the
//   machine boots from is a virtio disk too, comes first, and must be left alone.
// - virtio_network.cpp gets an address from the DHCP server of QEMU's user network.
#include <vtr/io/address.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/random/generator.hpp>

// Both, from hal/virtio/examples/virtio_image.cpp: change both.
bool run_guide(vtr::x86_64::pci_config_access& config, const vtr::pci::host_bridge& bridge,
               vtr::exec::executor& loop, vtr::exec::interrupt_source& interrupts,
               vtr::x86_64::idle_source& idle, vtr::x86_64::tsc_clock& clock,
               vtr::machine::msi_message disk_line, vtr::machine::msi_message card_line,
               vtr::random::key stack_secret, vtr::random::key dhcp_secret,
               void (*counted)(unsigned starts), void (*tell)(vtr::io::ipv4_address));

namespace {

bool has_address = false;

void counted(unsigned starts) { vtr::platform::print("start number %u\n", starts); }

void tell(vtr::io::ipv4_address address) {
  char text[16] = {};
  vtr::io::format(address, text);
  vtr::platform::print("my address: %s\n", text);
  has_address = !address.is_any();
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

  platform::entropy entropy;
  random::key stack_secret{0, 0}, dhcp_secret{0, 0};
  if (!random::make_key(entropy, stack_secret) || !random::make_key(entropy, dhcp_secret))
    return 1;
  const bool ran =
      run_guide(config, pci_bridge(), loop, interrupts, idle, clock, lines.message_for(0),
                lines.message_for(1), stack_secret, dhcp_secret, &counted, &tell);
  if (!ran || !has_address)
    return 1;
  print("guides virtio demo ok\n");
  return 0;
}
