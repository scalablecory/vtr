// The image code of e1000's usage guide, booted: hal/e1000/examples/e1000_pc.cpp itself is linked
// into this image (CMakeLists.txt), and asks for the router of QEMU's user network on each card.
#include <vtr/io/address.hpp>
#include <vtr/platform/pci_devices.hpp>
#include <vtr/platform/platform.hpp>

// From hal/e1000/examples/e1000_pc.cpp: change both.
int test_sockets(vtr::platform::pci_machine& pc, vtr::exec::executor& time,
                 vtr::platform::idle_source& idle, vtr::exec::interrupt_source& interrupts,
                 vtr::machine::msi_message line, vtr::io::ipv4_address router,
                 void (*print)(const char*, ...));

int vtr::platform::app_main() noexcept {
  tsc_clock clock;
  exec::executor time{time::clock_ref(clock)};
  exec::interrupt_source interrupts(time);
  interrupt_lines lines;
  lines.set_sink(&interrupts);
  idle_source idle;
  pci_machine pc = pci_devices();
  const int cards = test_sockets(pc, time, idle, interrupts, lines.message_for(0),
                                 io::ipv4_address::from_octets(10, 0, 2, 2), &print);
  const interrupt_counts woken = interrupts_taken();
  print("%d cards, woken %u times by them and %u by the timer\n", cards,
        static_cast<unsigned>(woken.device), static_cast<unsigned>(woken.timer));
  return cards == 3 && woken.device != 0 ? 0 : 1;
}
