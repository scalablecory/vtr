// Says hello on the serial port of a Raspberry Pi Pico 2, on a simulated one.
#include <cstdint>
#include <print>
#include <string_view>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>

using namespace vtr::regs;

// What a sender needs of the RP2350's UART: offsets, widths and bits from the data sheet.
struct data : reg<0x00, std::uint32_t, access::wo> {}; // a read would take a received byte
struct flags : reg<0x18, std::uint32_t, access::ro> {
  using fifo_full = field<flags, 5, 1, access::ro, bool>;
};

// The driver. False when the port takes no byte for a million looks: 6 ms or more at 150 MHz,
// and a byte takes 1 ms to leave at 9600 baud.
bool send(auto& uart, std::string_view text) {
  for (const unsigned char c : text) {
    for (int looks = 1; uart.template get<flags::fifo_full>(); ++looks)
      if (looks == 1'000'000)
        return false;
    uart.template write<data>(c);
  }
  return true;
}

// The bench: a chip with these two registers, whose data register prints what it is given.
int main() {
  sim_space<2> chip;
  chip.add<flags>();
  chip.add<data>(0, nullptr, [](void*, auto&, std::uint64_t byte) noexcept {
    std::print("{}", static_cast<char>(byte));
  });
  block uart(chip.bus());

  send(uart, "Hello from a Pico 2 that is still in the post.\n");

  chip.poke(flags::offset, flags::fifo_full::mask); // full, and nothing takes a byte out
  if (!send(uart, "Hello?\n"))
    std::println("the port is stuck");
}
