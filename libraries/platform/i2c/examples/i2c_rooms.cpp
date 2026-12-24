// Reads the temperature sensors of three rooms on one simulated I2C bus, all at once.
#include <array>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/i2c/sim.hpp>

namespace i2c = vtr::i2c;

// Shows one room. The sensor, a TMP117, has its temperature in register 0, two bytes, in
// steps of 1/128 of a degree.
vtr::task<void> show_room(const char* room, i2c::device auto& sensor, vtr::lease buffer) {
  buffer.append(3)[0] = std::byte{0x00}; // the register, then room for what it holds
  const auto done = co_await sensor.transfer(std::move(buffer), i2c::message::write_read(1, 2));
  if (!done.status) {
    const bool missing = done.status.error() == i2c::error::nack_address;
    std::printf("%s: %s\n", room, missing ? "no answer" : "the bus failed");
    co_return;
  }
  const auto bytes = done.buffer.bytes();
  const auto steps = static_cast<std::int16_t>(std::to_integer<unsigned>(bytes[1]) << 8 |
                                               std::to_integer<unsigned>(bytes[2]));
  if (steps == -32768) // what the chip has until it has measured once
    std::printf("%s: not yet\n", room);
  else
    std::printf("%s: %.2f C\n", room, steps / 128.0);
}

// The bench: what the simulated sensor does with each byte.
struct tmp117 final : i2c::sim::target {
  explicit tmp117(double celsius) : steps(static_cast<int>(celsius * 128)) {}
  int steps;
  int sent = 0;
  bool start(bool) noexcept override { return true; } // this address is mine
  bool write(std::uint8_t reg) noexcept override {
    sent = 0;
    return reg == 0; // the one register that this model has
  }
  std::uint8_t read(bool) noexcept override {
    return static_cast<std::uint8_t>(sent++ == 0 ? steps >> 8 : steps);
  }
};

int main() {
  std::array<std::array<std::byte, 3>, 3> storage; // outlives the bus that writes to it
  i2c::sim::controller<3> bus;                     // room for three chips
  tmp117 warm(21.5), cold(-18.25);
  bus.connect(i2c::address::seven(0x48), warm);
  bus.connect(i2c::address::seven(0x4a), cold);

  auto kitchen = bus.attach({.address = i2c::address::seven(0x48), .max_hz = 400'000});
  auto cellar = bus.attach({.address = i2c::address::seven(0x49), .max_hz = 400'000});
  auto freezer = bus.attach({.address = i2c::address::seven(0x4a), .max_hz = 400'000});
  if (!kitchen || !cellar || !freezer)
    return 1;

  vtr::start_detached(show_room("kitchen", *kitchen, vtr::lease::borrow(storage[0])));
  vtr::start_detached(show_room("cellar", *cellar, vtr::lease::borrow(storage[1])));
  vtr::start_detached(show_room("freezer", *freezer, vtr::lease::borrow(storage[2])));
  std::puts("asked; free to do something else");

  while (bus.in_flight() != 0)
    if (!bus.poll()) // resumes a task whose transaction has ended
      bus.advance_to(bus.next_due());
  std::printf("%lld us on the bus\n", static_cast<long long>(bus.now().ns / 1000));
}
