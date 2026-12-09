// The CMSDK UART driver on the host, over simulated registers: initialized for 115200
// baud from a 20 MHz clock, it writes a line the model collects. On a board the same
// driver takes a regs::mmio_bus at the UART's address (hal/cortex_m's setup does that).
#include <cstdint>
#include <cstdio>
#include <string>
#include <vtr/cortex_m/cmsdk_uart.hpp>
#include <vtr/regs/sim.hpp>

namespace c = vtr::cortex_m::cmsdk_uart;
using sim = vtr::regs::sim_space<8>;

int main() {
  sim s;
  std::string line;
  s.add<c::data>(
      0, nullptr,
      [](void* ctx, sim::slot&, std::uint64_t v) noexcept {
        static_cast<std::string*>(ctx)->push_back(static_cast<char>(v));
      },
      &line);
  s.add<c::state>(0); // never full
  s.add<c::ctrl>(0);
  s.add<c::bauddiv>(0);
  c::uart uart(s.bus());
  uart.init(20'000'000 / 115200);
  for (const char ch : std::string("hello from a CMSDK UART\n"))
    uart.put(ch);
  std::printf("divider %llu, control 0x%llx, wrote: %s",
              static_cast<unsigned long long>(s.peek(0x010)),
              static_cast<unsigned long long>(s.peek(0x008)), line.c_str());
  return line == "hello from a CMSDK UART\n" && uart.dropped() == 0 ? 0 : 1;
}
