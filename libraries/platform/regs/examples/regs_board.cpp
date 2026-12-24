// regs_hello's driver on the chip itself: the UART of an RP2350, at its address.
#include <cstdint>
#include <string_view>
#include <vtr/regs/regs.hpp>

using namespace vtr::regs;

struct data : reg<0x00, std::uint32_t, access::wo> {};
struct flags : reg<0x18, std::uint32_t, access::ro> {
  using fifo_full = field<flags, 5, 1, access::ro, bool>;
};

bool send(auto& uart, std::string_view text) {
  for (const unsigned char c : text) {
    for (int looks = 1; uart.template get<flags::fifo_full>(); ++looks)
      if (looks == 1'000'000)
        return false;
    uart.template write<data>(c);
  }
  return true;
}

// guide: board
// UART0 of an RP2350. The start-up code has set the clocks, the pins and the baud rate.
bool hello() {
  block uart(fixed_mmio_bus<0x4007'0000>{});
  return send(uart, "Hello from a Pico 2.\r\n");
}

// The same for an address that is known only when the program runs.
bool hello_at(std::uintptr_t address) {
  block uart(mmio_bus<>{address});
  return send(uart, "Hello from wherever I am.\r\n");
}
// guide: end
