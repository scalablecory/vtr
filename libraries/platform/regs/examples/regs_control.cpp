// Changes control bits in a register that also holds error flags, by hand and with the types,
// and prints each access to it.
#include <cstdint>
#include <print>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>

using namespace vtr::regs;

// guide: register
// The control register of a DMA channel in the RP2350. Writing 1 to an error flag clears it.
enum class size : std::uint8_t { byte, half, word };
struct control : reg<0x10, std::uint32_t, access::rw> {
  using enable = field<control, 0, 1, access::rw, bool>;
  using high_priority = field<control, 1, 1, access::rw, bool>;
  using data_size = field<control, 2, 2, access::rw, size>;
  using write_error = field<control, 29, 1, access::w1c, bool>;
  using read_error = field<control, 30, 1, access::w1c, bool>;
  using fields = field_list<write_error, read_error>; // the flags: written as 0 unless meant
};
// guide: end

int main() {
  sim_space<1> chip;
  chip.add<control>(control::enable::mask);

  // guide: trace
  // Prints each access; the bus passes it on.
  auto print = [](bool write, std::uint32_t offset, unsigned, std::uint64_t value) {
    std::println("  {} +{:02x}: {:08x}", write ? "write" : "read ", offset, value);
  };
  traced_bus bus(chip.bus(), print);
  block channel(bus);
  // guide: end

  auto report = [&chip] {
    const bool up = chip.peek(control::offset) & control::read_error::mask;
    std::println("  the read error is {}", up ? "kept" : "gone");
  };

  // guide: change
  chip.raise(control::offset, control::read_error::mask); // the channel hits a bad address
  std::println("by hand:");
  bus.write<std::uint32_t>(0x10, bus.read<std::uint32_t>(0x10) | 1u << 1);
  report();

  chip.raise(control::offset, control::read_error::mask);
  std::println("set:");
  channel.set<control::high_priority>(true);
  report();

  std::println("three at once:");
  channel.modify<control>([](value<control>& c) {
    c.set<control::enable>(false);
    c.set<control::high_priority>(false);
    c.set<control::data_size>(size::word);
  });
  report();

  std::println("clear, once it is dealt with:");
  channel.clear<control::read_error>();
  report();
  // guide: end
}
