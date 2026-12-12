// hal/arm on the host, over simulated registers: a PL011 writes a line the model collects,
// and a GICv2 raises an SGI on CPU interface 1 (what a core's doorbell does). On a board
// the same drivers take a regs::mmio_bus at the device tree's addresses.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vtr/arm/gicv2.hpp>
#include <vtr/arm/pl011.hpp>
#include <vtr/regs/sim.hpp>

namespace p = vtr::arm::pl011;
namespace g = vtr::arm::gic;
using sim = vtr::regs::sim_space<8>;

int main() {
  sim uart_regs;
  std::string line;
  uart_regs.add<p::dr>(
      0, nullptr,
      [](void* c, sim::slot&, std::uint64_t v) noexcept {
        static_cast<std::string*>(c)->push_back(static_cast<char>(v));
      },
      &line);
  uart_regs.add<p::fr>();
  uart_regs.add<p::cr>();
  uart_regs.add<p::imsc>();
  p::uart<sim::bus_type> uart(uart_regs.bus());
  uart.init();
  for (char c : std::string_view("hello from the PL011\n"))
    uart.put(c);
  std::printf("%s", line.c_str());

  sim dist, cpu;
  std::uint32_t sgir = 0;
  dist.add<g::d::sgir>(
      0, nullptr,
      [](void* c, sim::slot&, std::uint64_t v) noexcept {
        *static_cast<std::uint32_t*>(c) = static_cast<std::uint32_t>(v);
      },
      &sgir);
  g::gicv2<sim::bus_type, sim::bus_type> gic(dist.bus(), cpu.bus());
  if (!gic.send_sgi(0, 0x2))
    return 1;
  std::printf("GICD_SGIR 0x%08x: SGI 0 to CPU interface 1\n", sgir);
  return uart_regs.faults() == 0 && dist.faults() == 0 && sgir == 0x20000u ? 0 : 1;
}
