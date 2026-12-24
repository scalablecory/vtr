// Resets a device that hangs, through the port it is plugged into, and gives it back its
// addresses; then the same with a device that does not come back. Simulated, with its clock.
#include <cstddef>
#include <cstdint>
#include <print>
#include <string_view>
#include <vtr/pci/pcie.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>

namespace pci = vtr::pci;

namespace {
using board = pci::testing::sim_config<4>;

std::string_view text_of(pci::reset_state state) {
  switch (state) {
  case pci::reset_state::done:
    return "it answers";
  case pci::reset_state::no_device:
    return "nothing is plugged in";
  case pci::reset_state::link_down:
    return "the link did not come back";
  case pci::reset_state::timed_out:
    return "it never got ready";
  default:
    return "still going on";
  }
}

// guide: reset
// Resets what is behind `port` and programs it again. A driver sleeps where this moves the
// simulated clock.
bool revive(board& b, const pci::topology_view& found, std::size_t port) {
  const std::uint64_t start = b.now;
  pci::secondary_reset reset(pci::device(b, found[port].addr), b.now);
  while (const auto next = reset.poll(b.now))
    b.now = *next;
  std::println("  after {} ms: {}", (b.now - start) / 1000, text_of(reset.state()));
  if (reset.state() != pci::reset_state::done)
    return false;
  std::println("  its address is {:#x}",
               pci::device(b, found[port + 1].addr).read_bar(0).base.value);
  found.restore(b, port);
  std::println("  restored: {:#x}", pci::device(b, found[port + 1].addr).read_bar(0).base.value);
  return true;
}
// guide: end
} // namespace

int main() {
  board b;
  const auto port = b.add(board::none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  b.pcie(port, pci::port_type::root_port);
  const auto card = b.add(port, 0, 0, 0x8086, 0x10d3, 0x020000);
  b.bar(card, 0, 0x20000, pci::testing::bar_kind::mem32);
  b.pcie(card, pci::port_type::endpoint);
  b.snapshot();
  b.at(card).ready_after_reset = 250'000; // microseconds until it is up again

  pci::topology<4> found;
  pci::resources room;
  room.memory = {.base = 0xc000'0000, .size = 1 << 24};
  room.last_bus = 1;
  if (!pci::assign(b, room, found).complete())
    return 1;

  std::println("a card that needs 250 ms:");
  revive(b, found, 0);

  b.at(card).ready_after_reset = 60'000'000;
  std::println("a card that is broken:");
  revive(b, found, 0);
}
