// Reading a temperature sensor's register on a simulated I2C bus: a register read is one
// lease laid out as [register][two bytes], one transaction with a repeated START; then a
// read from an address nothing answers, which a driver sees as nack_address.
#include <array>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/i2c/sim.hpp>

namespace i2c = vtr::i2c;

namespace {
// A TMP117-like sensor: register 0x00 holds the temperature (0x0c80 = 25 degrees).
class sensor final : public i2c::sim::target {
public:
  bool start(bool) noexcept override { return true; }
  bool write(std::uint8_t b) noexcept override {
    reg_ = b;
    at_ = 0;
    return true;
  }
  std::uint8_t read(bool) noexcept override {
    const std::uint16_t v = reg_ == 0 ? 0x0c80 : 0;
    return static_cast<std::uint8_t>(at_++ == 0 ? v >> 8 : v);
  }

private:
  std::uint8_t reg_ = 0, at_ = 0;
};

vtr::task<void> run(i2c::sim::controller<2>& bus, int& status) {
  auto dev = bus.attach({i2c::address::seven(0x48), 400'000});
  auto absent = bus.attach({i2c::address::seven(0x49), 400'000});
  if (!dev || !absent) {
    status = 1;
    co_return;
  }
  std::array<std::byte, 3> storage{};
  vtr::lease l = vtr::lease::borrow(storage);
  l.append(3)[0] = std::byte{0x00};
  auto c = co_await dev->transfer(std::move(l), i2c::message::write_read(1, 2));
  if (!c.status) {
    status = 2;
    co_return;
  }
  const auto raw = static_cast<std::int16_t>(static_cast<unsigned>(c.buffer.bytes()[1]) << 8 |
                                             static_cast<unsigned>(c.buffer.bytes()[2]));
  std::printf("temperature %d.%02d C at %u Hz\n", raw / 128, (raw % 128) * 100 / 128,
              dev->clock_hz());
  auto none = co_await absent->transfer(std::move(c.buffer), i2c::message::write_read(1, 2));
  std::printf("0x49: %s\n", !none.status && none.status.error() == i2c::error::nack_address
                                ? "no device (nack_address)"
                                : "unexpected");
  status = raw == 0x0c80 && !none.status ? 0 : 3;
}
} // namespace

int main() {
  i2c::sim::controller<2> bus;
  sensor s;
  bus.connect(i2c::address::seven(0x48), s);
  int status = -1;
  vtr::start_detached(run(bus, status));
  for (int i = 0; i < 100 && status < 0; ++i)
    if (!bus.poll())
      bus.advance_to(bus.next_due());
  return status;
}
