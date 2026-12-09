// A UART-like device described with typed registers and driven through the simulated
// space: enable it, send a byte, acknowledge an interrupt.
#include <cstdint>
#include <cstdio>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>

using namespace vtr::regs;

namespace uart {
struct data : reg<0x00, std::uint32_t, access::wo> {
  using byte = field<data, 0, 8, access::rw>;
};
struct control : reg<0x04, std::uint32_t, access::rw> {
  using enable = field<control, 0, 1, access::rw, bool>;
  using tx_irq = field<control, 1, 1, access::rw, bool>;
  using fields = field_list<enable, tx_irq>;
};
struct irq : reg<0x08, std::uint32_t, access::w1c> {
  using tx_done = field<irq, 0, 1, access::w1c, bool>;
};
} // namespace uart

int main() {
  sim_space<4> s;
  s.add<uart::data>(0, nullptr, [](void*, sim_space<4>::slot& slot, std::uint64_t v) noexcept {
    std::printf("device sends '%c'\n", static_cast<char>(v));
    (void)slot;
  });
  s.add<uart::control>();
  s.add<uart::irq>();
  block b(s.bus());
  b.modify<uart::control>([](value<uart::control>& v) {
    v.set<uart::control::enable>(true).set<uart::control::tx_irq>(true);
  });
  b.set<uart::data::byte>('A');
  s.raise(uart::irq::offset, uart::irq::tx_done::mask); // the device finished
  if (b.read<uart::irq>().get<uart::irq::tx_done>())
    b.clear<uart::irq::tx_done>();
  std::printf("control %#x, irq %#x, faults %u\n", static_cast<unsigned>(s.peek(4)),
              static_cast<unsigned>(s.peek(8)), s.faults());
  return s.faults() == 0 && s.peek(8) == 0 ? 0 : 1;
}
