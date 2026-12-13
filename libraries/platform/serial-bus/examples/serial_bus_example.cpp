// A device on a simulated I2C bus: a one-register target answers at its address, a
// binding reads it, and an injected NAK shows the error a driver would see.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace sb = vtr::serial_bus;

namespace {
class counter final : public sb::sim::i2c_target {
public:
  std::uint8_t read() noexcept override { return n_++; }

private:
  std::uint8_t n_ = 40;
};
} // namespace

int main() {
  sb::sim::i2c_controller<1> bus;
  counter c;
  if (!bus.attach(0x42, c))
    return 1;
  sb::i2c_device dev(bus, 0x42);
  std::array<std::uint8_t, 2> r{};
  if (!dev.read(r))
    return 1;
  std::printf("read %u and %u from 0x%02x\n", r[0], r[1], dev.address());
  bus.inject({.transaction = 1, .at_byte = 0, .error = sb::bus_error::nak_address});
  const auto e = dev.read(r);
  std::printf("then: %s\n", e ? "ok" : "nak_address, as injected");
  return r[0] == 40 && r[1] == 41 && !e ? 0 : 1;
}
