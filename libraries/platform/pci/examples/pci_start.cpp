// Starts the disk of a board, and starts it again after a reset. The board is simulated: its
// configuration space, its clock, and a piece of memory for the disk's own registers.
#include <array>
#include <cstdint>
#include <print>
#include <vtr/pci/host.hpp>
#include <vtr/pci/reset.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>

namespace pci = vtr::pci;

namespace {
using board = pci::testing::sim_config<4>; // room for four functions

// guide: driver
// Its registers can be used, its interrupt 0 goes to the processor, and it may use memory.
auto start_disk(auto& pc, pci::address place) {
  auto registers = pc.open(place, {.bar = 0, .least = 0x1000});
  const vtr::dma_addr interrupt_controller{0xfee0'0000}; // a PC's
  const auto how = pc.send_interrupts(place, interrupt_controller, 48);
  std::println("the disk is version {:#x}, and interrupts by {}",
               registers.template read<std::uint32_t>(8), describe(how));
  registers.start_dma();
  return registers;
}
// guide: end

// A slot, and an NVMe disk in it. All the disk's registers are in BAR 0, the table of its 65
// interrupts too.
void build(board& b) {
  const auto slot = b.add(board::none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  b.pcie(slot, pci::port_type::root_port);
  const auto disk = b.add(slot, 0, 0, 0x1b36, 0x0010, 0x010802);
  b.bar(disk, 0, 0x4000, pci::testing::bar_kind::mem64);
  b.msix(disk, 65, 0, 0x2000, 0, 0x3000);
  b.pcie(disk, pci::port_type::endpoint);
}
} // namespace

int main() {
  board simulated;
  build(simulated);
  // The processor sees 256 MiB of PCI memory at 0x600000000; on the bus it is at 0xc0000000.
  pci::host_bridge bridge;
  bridge.add({vtr::bus_addr{0xc000'0000}, vtr::phys_addr{0x6'0000'0000}, 256u << 20});

  std::array<pci::node, 16> room;
  pci::topology_view found(room);
  if (!pci::assign(simulated, pci::resources_of(bridge, 0, 255), found).complete())
    return 1;

  // guide: host
  std::array<std::uint32_t, 0x1000> disk_registers{}; // stands for what is at 0x600000000
  disk_registers[2] = 0x1'0400;                       // NVMe 1.4
  const auto map = [&](vtr::phys_addr at, std::uint64_t) -> volatile void* {
    return &disk_registers[(at.value - 0x6'0000'0000) / 4];
  };
  struct no_dma {}; // a machine has its machine::dma_domain here
  pci::host pc(simulated.access(), bridge, map, no_dma{});

  const auto place = pc.first(pci::kind::nvme);
  if (!place)
    return 1;
  auto disk = start_disk(pc, *place);
  // guide: end

  // guide: reset
  // It hangs. The port that it is plugged into resets it.
  disk.stop_dma();
  const auto port = pci::port_above(pc.function(*place));
  if (!port)
    return 1;
  std::array<pci::saved_function, 4> storage;
  const auto now = [&] { return simulated.now; }; // microseconds
  const auto sleep = [&](std::uint64_t us) { simulated.now += us; };
  const auto reset = pci::reset_below(*port, storage, now, sleep);
  std::println("after {} ms: {}", reset.took_us / 1000, describe(reset.state));
  if (reset.complete())
    disk = start_disk(pc, *place);
  // guide: end
}
