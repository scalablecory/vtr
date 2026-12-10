// The NS16550 driver on the host, over simulated registers: initialized for 115200 baud
// from QEMU virt's 3.6864 MHz UART clock, it writes a line the model collects. On a board
// the same driver takes a regs::mmio_bus at the UART's address (hal/riscv's setup does).
#include <cstdint>
#include <cstdio>
#include <string>
#include <vtr/regs/sim.hpp>
#include <vtr/riscv/ns16550.hpp>

namespace n = vtr::riscv::ns16550;
using sim = vtr::regs::sim_space<8>;

namespace {
struct model {
  std::string line;
  bool dlab = false;
};
} // namespace

int main() {
  sim s;
  model m;
  s.add<n::thr_dll>(
      0, nullptr,
      [](void* ctx, sim::slot& sl, std::uint64_t v) noexcept {
        auto& x = *static_cast<model*>(ctx);
        if (!x.dlab)
          x.line.push_back(static_cast<char>(v));
        sl.value = v;
      },
      &m);
  s.add<n::ier_dlm>(0);
  s.add<n::fcr>(0);
  s.add<n::lcr>(
      0, nullptr,
      [](void* ctx, sim::slot& sl, std::uint64_t v) noexcept {
        static_cast<model*>(ctx)->dlab = (v & n::lcr_dlab) != 0;
        sl.value = v;
      },
      &m);
  s.add<n::lsr>(0x60); // transmitter always empty
  n::uart uart(s.bus());
  uart.init(3'686'400 / (16 * 115200));
  for (const char ch : std::string("hello from an NS16550\n"))
    uart.put(ch);
  std::printf("line control 0x%llx, wrote: %s", static_cast<unsigned long long>(s.peek(3)),
              m.line.c_str());
  return m.line == "hello from an NS16550\n" && uart.dropped() == 0 ? 0 : 1;
}
