// Tests the network socket of each Intel card of a PC, without an operating system.
#include "socket_check.hpp"

#include <array>
#include <vtr/core/failure.hpp>
#include <vtr/e1000/e1000e.hpp>
#include <vtr/e1000/igb.hpp>
#include <vtr/e1000/pci.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/x86_64/x86_64.hpp>

// guide: card
namespace hw = vtr::x86_64; // the processor's side of an image
namespace e1000 = vtr::e1000;

struct pc_machine {
  hw::pci_config_access& config;           // the way to the PCI devices' settings
  const vtr::pci::host_bridge& bridge;     // where the processor sees their registers
  vtr::exec::executor& loop;               // runs the tasks
  vtr::exec::interrupt_source& interrupts; // brings the devices' interrupts to them
  hw::idle_source& idle;                   // sleeps until an interrupt
};
using pci_device = vtr::pci::device<hw::pci_config_access>;

// One card of the machine, and all that its driver works with. `Chip` is e1000::e1000e_chip or
// e1000::igb_chip.
template <class Chip>
struct pc_card {
  using driver = e1000::nic_device<vtr::regs::mmio_bus<>, hw::identity_dma, Chip>;

  e1000::pci_function registers;
  hw::identity_dma dma; // the card sees memory as the processor does
  alignas(128) std::array<std::byte, driver::memory_needed(256, 256)> rings{};
  vtr::paged_buffer_pool<> buffers{2048}; // one frame each; 255 wait in the card
  driver card; // the last member, so that it stops the card before the others go

  // `interrupt` is what the card sends when a frame has come.
  bool start(pci_device& device, const pc_machine& m, vtr::machine::msi_message interrupt) {
    return registers.probe(device, m.bridge, hw::uncached_mmio{}) &&
           registers.set_msix(0, interrupt) &&
           card.init(vtr::regs::mmio_bus<>(registers.registers()), dma, rings, buffers,
                     {.rx_vector = 0})
               .has_value();
  }
};
// guide: end

int test_sockets(pc_machine& m, vtr::machine::msi_message interrupt, vtr::io::ipv4_address router,
                 void (*print)(const char*, ...));

namespace {

// guide: sockets
template <class Chip>
vtr::task<void> test_socket(pc_card<Chip>& pc, vtr::exec::executor& loop,
                            vtr::io::ipv4_address router, void (*print)(const char*, ...)) {
  try {
    const auto state = co_await check_socket(pc.card, pc.buffers, loop, router);
    print("%s\n", state == socket_state::good   ? "good"
                  : state == socket_state::dead ? "dead"
                                                : "no router answers");
  } catch (const vtr::failure& failed) {
    print("the card fails: %s\n", failed.what());
  }
}

template <class Chip>
void test_card(pci_device& device, pc_machine& m, vtr::machine::msi_message interrupt,
               vtr::io::ipv4_address router, void (*print)(const char*, ...)) {
  static pc_card<Chip> pc; // 40 KB: too large for some stacks
  if (!pc.start(device, m, interrupt)) {
    print("the card does not start\n");
    return;
  }
  vtr::exec::run(m.loop, test_socket(pc, m.loop, router, print), m.idle, m.interrupts, pc.card);
  pc.card.shutdown(); // or the card goes on writing into the buffers
}
} // namespace

// Returns how many Intel cards there are that this driver knows.
int test_sockets(pc_machine& m, vtr::machine::msi_message interrupt, vtr::io::ipv4_address router,
                 void (*print)(const char*, ...)) {
  int found = 0;
  vtr::pci::enumerate(m.config, [&](pci_device& device) {
    if (device.vendor() != e1000::pci_vendor_intel)
      return;
    if (device.device_id() == e1000::device_82574l) {
      ++found;
      print("82574L: ");
      test_card<e1000::e1000e_chip>(device, m, interrupt, router, print);
    } else if (device.device_id() == e1000::device_82576) {
      ++found;
      print("82576: ");
      test_card<e1000::igb_chip>(device, m, interrupt, router, print);
    }
  });
  return found;
}
// guide: end
