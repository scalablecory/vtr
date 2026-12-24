// Lists the addresses of an I2C bus at which a chip answers.
#include <array>
#include <cstdio>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace sb = vtr::serial_bus;

// guide: scan
// Reads one byte at each address. A chip that is there acknowledges the address first.
void scan(sb::i2c_controller auto& bus) {
  int found = 0;
  for (std::uint8_t address = 0x08; address <= 0x77; ++address) {
    std::array<std::uint8_t, 1> byte{};
    const auto answer = sb::i2c_device(bus, address).read(byte);
    if (answer) {
      std::printf("0x%02x answers\n", address);
      ++found;
    } else if (answer.error() == sb::bus_error::arbitration) {
      std::puts("a line is held low: look for a short, a missing pull-up or a stuck chip");
      return;
    } else if (answer.error() != sb::bus_error::nak_address) {
      std::printf("0x%02x: the controller gave up\n", address);
    }
  }
  std::printf("%d found\n", found);
}
// guide: end

struct chip final : sb::sim::i2c_target {}; // acknowledges, which is all that a scan asks

int main() {
  sb::sim::i2c_controller<2> bus;
  chip clock, memory;
  bus.attach(0x68, clock);
  bus.attach(0x57, memory);
  scan(bus);

  bus.inject({.transaction = bus.transactions(), .error = sb::bus_error::arbitration, .count = 0});
  scan(bus);
}
