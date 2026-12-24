// Resets a device that hangs, through the port it is plugged into, and gives it back its
// addresses; then the same with two that do not come back. Simulated, with its clock.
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

// guide: reset
std::string_view text_of(pci::reset_state state) {
  switch (state) {
  case pci::reset_state::done:
    return "it answers";
  case pci::reset_state::no_device:
    return "no link, and there was none before";
  case pci::reset_state::link_down:
    return "the link did not come back";
  case pci::reset_state::timed_out:
    return "it never got ready";
  default:
    return "still going on";
  }
}

// Resets the port that a card is plugged into, and programs again all that is behind it. A
// driver sleeps where this moves the simulated clock.
bool revive(board& b, const pci::topology_view& found, std::size_t card) {
  const std::size_t port = found[card].parent;
  if (port == pci::node::none)
    return false; // on the first bus: there is no port to reset
  const std::uint64_t start = b.now;
  pci::secondary_reset reset(pci::device(b, found[port].addr), b.now);
  while (const auto next = reset.poll(b.now))
    b.now = *next;
  std::println("  after {} ms: {}", (b.now - start) / 1000, text_of(reset.state()));
  if (reset.state() != pci::reset_state::done)
    return false;

  pci::device device(b, found[card].addr);
  std::println("  its address is {:#x}", device.read_bar(0).base.value);
  pci::subtree_restore restoring(b, found, port, b.now);
  while (const auto next = restoring.poll(b.now))
    b.now = *next;
  std::println("  restored: {:#x}, {} missing", device.read_bar(0).base.value, restoring.missing());
  return restoring.missing() == 0;
}
// guide: end
} // namespace

int main() {
  // guide: card
  board pc;
  const auto port = pc.add(board::none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  pc.pcie(port, pci::port_type::root_port);
  const auto card = pc.add(port, 0, 0, 0x8086, 0x10d3, 0x020000);
  pc.bar(card, 0, 0x20000, pci::testing::bar_kind::mem32);
  pc.pcie(card, pci::port_type::endpoint);
  pc.snapshot(); // a reset brings back these registers

  pc.at(card).ready_after_reset = 250'000; // microseconds
  // guide: end

  pci::topology<4> found;
  pci::resources room;
  room.memory = {.base = 0xc000'0000, .size = 1 << 24};
  room.last_bus = 1;
  if (!pci::assign(pc, room, found).complete())
    return 1;

  // guide: use
  const auto at = found.find({.bus = 1, .device = 0, .function = 0});
  if (!at)
    return 1;
  std::println("a card that needs 250 ms:");
  revive(pc, found, *at);

  pc.at(card).ready_after_reset = 60'000'000;
  std::println("a card that is broken:");
  revive(pc, found, *at);

  pc.fail(card); // from now on it answers nothing, and its link is down
  std::println("a card that was pulled out:");
  revive(pc, found, *at);
  // guide: end
}
