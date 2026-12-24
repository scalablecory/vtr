// Lists the addresses of an I2C bus at which a chip answers.
#include <cstdio>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace sb = vtr::serial_bus;

// guide: scan
// Calls each address and sends nothing. A chip that is there acknowledges its address.
void scan(sb::i2c_controller auto& bus) {
  int found = 0;
  for (std::uint8_t address = 0x08; address <= 0x77; ++address) {
    const auto answer = sb::i2c_device(bus, address).write({});
    if (answer) {
      std::printf("0x%02x answers\n", address);
      ++found;
    } else if (answer.error() != sb::bus_error::nak_address) {
      std::puts("the bus itself fails: look for a shorted line or a missing pull-up");
      return;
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
