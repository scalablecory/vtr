// A board whose firmware has not touched PCI: numbers the buses, and gives each device its
// addresses. The board is simulated.
#include <array>
#include <print>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>

namespace pci = vtr::pci;

namespace {
// guide: board
using board = pci::testing::sim_config<8>; // room for eight functions

// Two slots: a disk in the first; in the second a graphics card that wants 1 GiB.
void build(board& b) {
  using enum pci::testing::bar_kind;
  const auto slot1 = b.add(board::none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  const auto slot2 = b.add(board::none, 2, 0, 0x1b36, 0x000c, 0x060400, 1);
  for (const auto slot : {slot1, slot2})
    b.pcie(slot, pci::port_type::root_port);

  const auto disk = b.add(slot1, 0, 0, 0x1b36, 0x0010, 0x010802);
  b.bar(disk, 0, 0x4000, mem64);
  b.pcie(disk, pci::port_type::endpoint);

  const auto graphics = b.add(slot2, 0, 0, 0x1002, 0x67df, 0x030000);
  b.bar(graphics, 0, 1u << 30, mem32);
  b.pcie(graphics, pci::port_type::endpoint);
}
// guide: end
} // namespace

int main() {
  // guide: assign
  board b;
  build(b);
  // The processor sees 256 MiB of PCI memory at 0x600000000; on the bus it is at 0xc0000000.
  pci::host_bridge bridge;
  bridge.add({vtr::bus_addr{0xc000'0000}, vtr::phys_addr{0x6'0000'0000}, 256u << 20});

  std::array<pci::node, 16> room;
  pci::topology_view found(room);
  const auto result = pci::assign(b, pci::resources_of(bridge, 0, 255), found);
  std::println("{} functions, {} of them bridges; {} without an address", result.functions,
               result.bridges, result.unassigned);
  if (result.dropped != 0 || result.bus_overflow != 0)
    std::println("and more than `room` or the bus numbers have room for: they stay off");
  for (const pci::node& n : found)
    if (!n.bridge())
      std::println("  {:02x}:{:02x}.{} {:04x}:{:04x} wants {} KiB: {}", n.addr.bus, n.addr.device,
                   n.addr.function, n.vendor, n.device_id, n.bar[0].size >> 10,
                   n.complete() ? "it has them" : "no room, leave it off");
  // guide: end
}
