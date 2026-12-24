// Counts starts in a simulated EEPROM, and then with all that can go wrong on the way.
#include "i2c_starts.hpp"

#include <array>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/i2c/sim.hpp>

namespace i2c = vtr::i2c;
using bus_type = i2c::sim::controller<1>;

// guide: chip
struct at24c02 final : i2c::sim::target {
  explicit at24c02(const bus_type& b) : bus(b) { memory.fill(0xff); }
  const bus_type& bus; // for the time
  std::array<std::uint8_t, 256> memory;
  std::uint8_t at = 0; // the next byte's address; after 255 comes 0
  int got = 0;         // bytes written to it in this transaction
  bool write_protected = false;
  vtr::time::instant ready{};

  bool start(bool read) noexcept override {
    if (!read)
      got = 0;
    return bus.now() >= ready; // false: the address is not acknowledged
  }
  bool write(std::uint8_t byte) noexcept override {
    if (got++ == 0) {
      at = byte;
    } else {
      if (!write_protected)
        memory[at] = byte;
      at = static_cast<std::uint8_t>((at & ~7) | ((at + 1) & 7)); // round in 8 bytes
    }
    return true;
  }
  std::uint8_t read(bool) noexcept override { return memory[at++]; }
  void stop() noexcept override {
    if (got > 1)
      ready = bus.now() + vtr::time::milliseconds(5);
    got = 0;
  }
};
// guide: end

vtr::task<void> show_start(i2c::device auto& memory, vtr::lease buffer) {
  const auto number = co_await starts::count_start(memory, std::move(buffer));
  if (number)
    std::printf("start number %u\n", *number);
  else if (number.error() == i2c::error::nack_address)
    std::puts("no answer");
  else if (number.error() == i2c::error::bus_stuck)
    std::puts("a line is held low");
  else if (number.error() == i2c::error::clock_stretch_timeout)
    std::puts("the chip holds the clock");
  else
    std::puts("the number was not kept");
}

int main() {
  std::array<std::byte, 5> storage;
  bus_type bus;
  at24c02 part(bus);
  bus.connect(i2c::address::seven(0x50), part);
  auto memory = bus.attach({.address = i2c::address::seven(0x50), .max_hz = 100'000});
  if (!memory)
    return 1;

  const auto start = [&] {
    vtr::start_detached(show_start(*memory, vtr::lease::borrow(storage)));
    while (bus.in_flight() != 0)
      if (!bus.poll())
        bus.advance_to(bus.next_due());
  };
  // guide: faults
  start();
  start();

  bus.stick_bus(5); // SDA is held low, for five clocks more
  start();
  bus.stick_bus(100); // and now for good
  start();
  bus.unstick_bus();

  bus.stretch(0, vtr::time::milliseconds(30)); // the chip stops the clock, once
  start();
  part.write_protected = true;
  start();
  part.write_protected = false;

  const auto before = bus.now();
  part.ready = vtr::time::instant::max(); // a chip that never gets ready
  start();
  std::printf("gave up after %lld ms\n",
              static_cast<long long>((bus.now() - before).ns / 1'000'000));
  // guide: end
}
