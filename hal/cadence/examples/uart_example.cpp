// The Cadence UART on the host, over simulated registers: initialized for 115200 baud from
// QEMU xlnx-zcu102's 100 MHz reference, it writes a line the model collects. On a board
// the same driver takes a regs::mmio_bus at the device tree's address.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vtr/cadence/uart.hpp>
#include <vtr/regs/sim.hpp>

namespace u = vtr::cadence::uart_regs;
using sim = vtr::regs::sim_space<8>;

int main() {
  sim s;
  std::string line;
  s.add<u::cr>();
  s.add<u::mr>();
  s.add<u::idr>();
  s.add<u::baudgen>();
  s.add<u::bauddiv>();
  s.add<u::sr>();
  s.add<u::fifo>(
      0, nullptr,
      [](void* c, sim::slot&, std::uint64_t v) noexcept {
        static_cast<std::string*>(c)->push_back(static_cast<char>(v));
      },
      &line);
  vtr::cadence::uart<sim::bus_type> uart(s.bus());
  if (!uart.init(100'000'000, 115200))
    return 1;
  for (char c : std::string_view("hello from the Cadence UART\n"))
    uart.put(c);
  std::printf("%s", line.c_str());
  return s.faults() == 0 ? 0 : 1;
}
