// Resets a card that hangs, through the port it is plugged into; then the same with two that do
// not come back. Simulated, with its clock.
#include <array>
#include <cstdint>
#include <print>
#include <vtr/pci/reset.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>

namespace pci = vtr::pci;

namespace {
using board = pci::testing::sim_config<4>;

// guide: reset
// Resets the port above `card`. A driver sleeps where this moves the simulated clock.
void revive(board& b, pci::device<board> card) {
  const auto port = pci::port_above(card);
  if (!port)
    return;                                   // on the first bus: there is no port to reset
  std::array<pci::saved_function, 8> storage; // the port, and seven functions behind it
  const auto did = pci::reset_below(
      *port, storage, [&] { return b.now; }, [&](std::uint64_t us) { b.now += us; });
  std::println("  after {} ms: {}", did.took_us / 1000, describe(did.state));
  if (did.complete())
    std::println("  its address is {:#x} again", card.read_bar(0).base.value);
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

  pc.at(card).ready_after_reset = 250'000; // microseconds
  // guide: end

  pci::topology<4> found;
  pci::resources room;
  room.memory = {.base = 0xc000'0000, .size = 1 << 24};
  room.last_bus = 1;
  if (!pci::assign(pc, room, found).complete())
    return 1;

  // guide: use
  const pci::device device(pc, {.bus = 1, .device = 0, .function = 0});
  std::println("a card that needs 250 ms:");
  revive(pc, device);

  pc.at(card).ready_after_reset = 60'000'000;
  std::println("a card that is broken:");
  revive(pc, device);

  pc.fail(card); // from now on it answers nothing, and its link is down
  std::println("a card that was pulled out:");
  revive(pc, device);
  // guide: end
}
