// regs_hello's driver on the chip itself: the UART of an RP2350, at its address.
#include <cstdint>
#include <string_view>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/wait.hpp>

using namespace vtr::regs;

struct data : reg<0x00, std::uint32_t, access::wo> {};
struct flags : reg<0x18, std::uint32_t, access::ro> {
  static constexpr bit<5> fifo_full{};
};

bool send(auto& uart, std::string_view text, auto limit, auto& clock) {
  for (const unsigned char c : text) {
    if (!wait_until(uart, flags::fifo_full, false, limit, clock))
      return false;
    uart.write(data{}, c);
  }
  return true;
}

// guide: board
// The RP2350's TIMER0 counts microseconds. An hour and twelve minutes fit into 32 bits, and the
// difference of two readings is right when it starts again from 0.
struct count : reg<0x28, std::uint32_t, access::ro> {};
struct board_clock {
  block<fixed_mmio_bus<0x400b'0000>> timer;
  std::uint32_t now() noexcept { return timer.read(count{}).raw(); }
};

// UART0 of an RP2350. The start-up code has set the clocks, the pins and the baud rate.
bool hello() {
  block uart(fixed_mmio_bus<0x4007'0000>{});
  board_clock clock;
  return send(uart, "Hello from a Pico 2.\r\n", 5000u, clock);
}
// guide: end

// guide: anywhere
// The time that nobody told us: it counts the looks.
struct looks {
  unsigned seen = 0;
  unsigned now() noexcept { return seen++; }
};

// A UART whose address is known only when the program runs, on a board whose clock is not. A
// million looks take many times longer than a byte.
bool hello_at(std::uintptr_t address) {
  block uart(mmio_bus<>{address});
  looks clock;
  return send(uart, "Hello from wherever I am.\r\n", 1'000'000u, clock);
}
// guide: end
