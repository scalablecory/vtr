// The firmware property channel on the host, over the mailbox register model: asks for
// the board revision, the ARM's memory and the UART clock, as a board's composition root
// does at start-up. On a board the mailbox bus is a regs::mmio_bus at the device tree's
// address and the buffer's memory policy is the platform's non-coherent DMA memory.
#include "../tests/models.hpp"
#include <array>
#include <cstdio>
#include <vtr/bcm2835/firmware.hpp>

namespace m = vtr::bcm2835::model;

int main() {
  alignas(64) static std::array<std::uint8_t, 512> ram{};
  m::mailbox_model hw;
  hw.ram = ram.data();
  hw.ram_bus = 0xc0001000;
  hw.ram_size = ram.size();
  m::test_memory::base = ram.data();
  m::test_memory::phys_base = 0x1000;
  vtr::bcm2835::firmware<m::bus, m::test_memory> fw(
      hw.s.bus(), {reinterpret_cast<std::uint32_t*>(ram.data()), 32}, 0xc0000000);
  const auto rev = fw.board_revision();
  const auto mem = fw.arm_memory();
  const auto uart = fw.clock_rate(vtr::bcm2835::clock_id::uart);
  if (!rev || !mem || !uart) {
    std::puts("firmware example: a call failed");
    return 1;
  }
  std::printf("board revision %06x, ARM memory %u MiB at 0x%x, UART clock %u Hz\n", *rev,
              mem->size >> 20, mem->base, *uart);
  return 0;
}
