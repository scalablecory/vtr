// The image code of e1000's usage guide, booted: hal/e1000/examples/e1000_pc.cpp itself is linked
// into this image (CMakeLists.txt), and asks for the router of QEMU's user network on each card.
#include <vtr/io/address.hpp>
#include <vtr/platform/platform.hpp>

// From hal/e1000/examples/e1000_pc.cpp: change both.
struct pc_machine {
  vtr::x86_64::pci_config_access& config;
  const vtr::pci::host_bridge& bridge;
  vtr::exec::executor& loop;
  vtr::exec::interrupt_source& interrupts;
  vtr::x86_64::idle_source& idle;
};
int test_sockets(pc_machine& m, vtr::machine::msi_message interrupt, vtr::io::ipv4_address router,
                 void (*print)(const char*, ...));

int vtr::platform::app_main() noexcept {
  tsc_clock clock;
  exec::executor loop{time::clock_ref(clock)};
  exec::interrupt_source interrupts(loop);
  interrupt_lines lines;
  lines.set_sink(&interrupts);
  idle_source idle;
  config_access config = pci_config();
  pc_machine machine{config, pci_bridge(), loop, interrupts, idle};
  const int cards = test_sockets(machine, lines.message_for(0),
                                 io::ipv4_address::from_octets(10, 0, 2, 2), &print);
  print("%d cards\n", cards);
  return cards == 3 ? 0 : 1;
}
