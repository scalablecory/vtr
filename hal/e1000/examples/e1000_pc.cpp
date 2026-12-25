// Tests the network socket of each Intel card of a PC, without an operating system.
#include "socket_check.hpp"

#include <vtr/core/failure.hpp>
#include <vtr/e1000/card.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/x86_64/x86_64.hpp>

// guide: cards
namespace hw = vtr::x86_64; // the processor's side of an image
namespace e1000 = vtr::e1000;
using pc_type = vtr::pci::host<hw::pci_config_access, hw::uncached_mmio, hw::identity_dma>;

// Tests the socket of each card that has the chip `Chip`, and returns how many there are.
template <class Chip>
int test_cards(const char* name, pc_type& pc, vtr::exec::executor& time, hw::idle_source& idle,
               vtr::exec::interrupt_source& interrupts, vtr::machine::msi_message line,
               vtr::io::ipv4_address router, void (*print)(const char*, ...)) {
  // Static, because the card's 31 KB are too much for some stacks: the first call's `pc` and `time`
  // are the ones that it keeps.
  static vtr::paged_buffer_pool<> buffers{2048}; // one frame each
  static e1000::card<Chip, pc_type, vtr::exec::executor> card(pc, time, buffers);
  int found = 0;
  for (const vtr::pci::address place : pc.all(e1000::is_card<Chip>)) {
    ++found;
    try {
      card.start(place, {.interrupt = line});
      const auto state =
          vtr::exec::run(time, check_socket(card, buffers, time, router), idle, interrupts, card);
      print("%s: %s\n", name,
            state == socket_state::good   ? "good"
            : state == socket_state::dead ? "dead"
                                          : "no router answers");
    } catch (const vtr::failure& failed) {
      print("%s: %s\n", name, failed.what());
    }
    card.shutdown(); // which gives its buffers back
  }
  return found;
}
// guide: end

// guide: sockets
// Returns how many Intel cards there are that this driver knows. `line` is the message that they
// send when a frame has come.
int test_sockets(pc_type& pc, vtr::exec::executor& time, hw::idle_source& idle,
                 vtr::exec::interrupt_source& interrupts, vtr::machine::msi_message line,
                 vtr::io::ipv4_address router, void (*print)(const char*, ...)) {
  return test_cards<e1000::e1000e_chip>("82574L", pc, time, idle, interrupts, line, router, print) +
         test_cards<e1000::igb_chip>("82576", pc, time, idle, interrupts, line, router, print);
}
// guide: end
