// Changes control bits in a register that also holds error flags, by hand and with the types,
// and prints each access to it. Then the same on one of sixteen channels.
#include <cstdint>
#include <print>
#include <vtr/regs/array.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>

using namespace vtr::regs;

// guide: register
// The control register of a DMA channel in the RP2350. Bits 29 and 30 are error flags: writing
// 1 to one clears it.
enum class size : std::uint8_t { byte, half, word };
struct control : reg<0x10, std::uint32_t, access::rw, w1c<29, 30>> {
  static constexpr bit<0> enable{};
  static constexpr bit<1> high_priority{};
  static constexpr bits<2, 2, size> data_size{};
  static constexpr bit<29> write_error{};
  static constexpr bit<30> read_error{};
};
// guide: end

int main() {
  sim_space<2> chip;
  chip.add(control{});

  // guide: trace
  // Prints each access; the bus passes it on.
  auto print = [](bool write, std::uint32_t offset, unsigned, std::uint64_t value) {
    std::println("  {} +{:02x}: {:08x}", write ? "write" : "read ", offset, value);
  };
  traced_bus bus(chip.bus(), print);
  block channel(bus);
  // guide: end
  chip.poke(control::offset, control::enable.mask);

  auto report = [&chip] {
    const bool up = chip.peek(control::offset) & control::read_error.mask;
    std::println("  the read error is {}", up ? "kept" : "gone");
  };

  // guide: change
  chip.raise(control::offset, control::read_error.mask); // the channel hits a bad address
  std::println("by hand:");
  bus.write<std::uint32_t>(0x10, bus.read<std::uint32_t>(0x10) | 1u << 1);
  report();

  chip.raise(control::offset, control::read_error.mask);
  std::println("set:");
  channel.set(control::high_priority, true);
  report();

  std::println("three at once:");
  channel.set(control::enable(false), control::high_priority(false),
              control::data_size(size::word));
  report();

  std::println("clear, once it is dealt with:");
  channel.clear(control::read_error);
  report();
  // guide: end

  chip.add(0xd0, 4, access::rw);
  // guide: channels
  using channels = array<0x00, 0x40, 16>; // sixteen of them, 0x40 bytes apart
  std::println("channel 3:");
  at(channel, channels{}, 3).set(control::enable, true);
  // guide: end
}
