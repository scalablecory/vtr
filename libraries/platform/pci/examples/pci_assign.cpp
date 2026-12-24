// A board whose firmware has not touched PCI: numbers the buses, gives each device its
// addresses, and starts the disk. The board is simulated.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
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
  b.msix(disk, 65, 0, 0x2000, 0, 0x3000); // the table of 65 interrupts, in BAR 0
  b.pcie(disk, pci::port_type::endpoint);

  const auto graphics = b.add(slot2, 0, 0, 0x1002, 0x67df, 0x030000);
  b.bar(graphics, 0, 1u << 30, mem32);
  b.pcie(graphics, pci::port_type::endpoint);
}
// guide: end

// guide: assign
// The processor sees 256 MiB of PCI memory at 0x600000000; on the bus it is at 0xc0000000.
pci::host_bridge host_bridge() {
  pci::host_bridge host;
  host.add({vtr::bus_addr{0xc000'0000}, vtr::phys_addr{0x6'0000'0000}, 256u << 20});
  return host;
}

void assign(board& b, const pci::host_bridge& host, pci::topology_view& found) {
  const auto result = pci::assign(b, pci::resources_of(host, 0, 255), found);
  std::println("{} functions, {} of them bridges; {} without an address", result.functions,
               result.bridges, result.unassigned);
  if (result.dropped != 0 || result.bus_overflow != 0)
    std::println("and more than `found` or the bus numbers have room for: they stay off");
  for (const pci::node& n : found)
    if (!n.bridge())
      std::println("  {:02x}:{:02x}.{} {:04x}:{:04x} wants {} KiB: {}", n.addr.bus, n.addr.device,
                   n.addr.function, n.vendor, n.device_id, n.bar[0].size >> 10,
                   n.complete() ? "it has them" : "no room, leave it off");
}
// guide: end

// guide: driver
// Gets the NVMe disk ready to work: its registers, one interrupt, and leave to read and write
// memory. Returns the physical address of the registers, or nothing. `map` makes them usable.
std::optional<vtr::phys_addr> start_disk(board& b, const pci::host_bridge& host,
                                         const pci::topology_view& found, auto map) {
  for (const pci::node& n : found) {
    if (n.class_code != 0x010802 || !n.complete())
      continue;
    pci::device device(b, n.addr);
    const pci::bar bar = device.read_bar(0);
    const auto registers = host.to_phys(bar.base, bar.size);
    pci::msix_info msix;
    if (!registers || !device.read_msix(msix) || msix.table_bar != 0 || !msix.table_fits(bar))
      continue;
    device.set_command(pci::cmd::memory | pci::cmd::bus_master);
    pci::write_msix_entry(map(*registers + msix.table_offset), 0, 0xfee0'0000, 48);
    device.enable_msix(msix, true);
    return registers;
  }
  return std::nullopt;
}
// guide: end
} // namespace

int main() {
  // guide: use
  board b;
  build(b);
  const pci::host_bridge host = host_bridge();
  pci::topology<16> found;
  assign(b, host, found);

  std::array<volatile std::uint32_t, 65 * 4> table{}; // stands for the disk's own
  const auto registers = start_disk(b, host, found, [&](vtr::phys_addr) { return table.data(); });
  if (registers)
    std::println("the disk: registers at {:#x}, interrupt 0 writes {} to {:#x}", registers->value,
                 std::uint32_t{table[2]}, std::uint32_t{table[0]});
  // guide: end
}
