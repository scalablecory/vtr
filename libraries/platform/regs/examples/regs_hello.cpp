// Says hello on the serial port of a Raspberry Pi Pico 2, on a simulated one.
#include <chrono>
#include <cstdint>
#include <deque>
#include <print>
#include <string_view>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/regs/wait.hpp>

using namespace vtr::regs;
using namespace std::chrono_literals;

// What a sender needs of the RP2350's UART: offsets, widths and bits from the data sheet.
struct data : reg<0x00, std::uint32_t, access::wo> {}; // a read would take a received byte
struct flags : reg<0x18, std::uint32_t, access::ro> {
  static constexpr bit<5> fifo_full{};
};

// The driver. False when the port takes no byte for 5 ms: at 9600 baud one leaves in 1 ms.
bool send(auto& uart, std::string_view text, auto& clock) {
  for (const unsigned char c : text) {
    if (!wait_until(uart, flags::fifo_full, false, 5ms, clock))
      return false;
    uart.write(data{}, c);
  }
  return true;
}

// The bench: a chip with these two registers, and the bytes that wait in it, 32 at most. One
// leaves while the driver looks at the flags, if there is a cable.
int main() {
  std::deque<char> fifo;
  bool cable = true;
  sim_space<2> chip;
  chip.add(data{}, on_write([&](std::uint32_t c) { fifo.push_back(static_cast<char>(c)); }));
  chip.add(flags{}, on_read([&] {
             if (cable && !fifo.empty()) {
               std::print("{}", fifo.front());
               fifo.pop_front();
             }
             return flags::fifo_full(fifo.size() == 32);
           }));
  block uart(chip.bus());
  std::chrono::steady_clock clock;

  send(uart, "Hello from a Pico 2 that is still in the post.\n", clock);
  while (!fifo.empty()) // the last bytes
    (void)uart.get(flags::fifo_full);

  cable = false;
  if (!send(uart, "Is there anybody at the other end of this cable?\n", clock))
    std::println("the port is stuck");
}
