// Erases a sector of a W25Q flash chip over SPI, and waits for it no longer than the data
// sheet allows. Then breaks each transfer in turn, to see that the driver notices.
#include <array>
#include <cstdio>
#include <initializer_list>
#include <vector>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace sb = vtr::serial_bus;

// guide: driver
// The part of a W25Q's driver that an erase needs.
template <sb::spi_endpoint Bus, sb::delay Delay>
class flash {
public:
  flash(Bus& bus, Delay& delay) : bus_(bus), delay_(delay) {}

  // Is a Winbond chip there? SPI has no acknowledge, so ask the chip who it is.
  sb::result<void> probe() {
    std::array<std::uint8_t, 3> id{};
    if (const auto sent = command({0x9f}, id); !sent)
      return sent;
    if (id[0] != 0xef)
      return std::unexpected(sb::device_error::wrong_id);
    return {};
  }

  // Erases the 4 KiB that hold `address`: 45 ms as a rule, 400 ms at most.
  sb::result<void> erase(std::uint32_t address) {
    if (const auto sent = command({0x06}); !sent) // allow the next command to write
      return sent;
    if (const auto sent = command({0x20, byte(address >> 16), byte(address >> 8), byte(address)});
        !sent)
      return sent;
    for (int ms = 0; ms <= 400; ++ms) {
      std::array<std::uint8_t, 1> status{};
      if (const auto sent = command({0x05}, status); !sent)
        return sent;
      if ((status[0] & 1) == 0) // no longer busy
        return {};
      delay_.wait_us(1000);
    }
    return std::unexpected(sb::device_error::not_ready);
  }

private:
  static std::uint8_t byte(std::uint32_t v) { return static_cast<std::uint8_t>(v); }
  // One command: the chip select goes low, `out` goes out, `in` comes back, and it goes high.
  sb::result<void> command(std::initializer_list<std::uint8_t> out,
                           std::span<std::uint8_t> in = {}) {
    return bus_.transfer(std::span(out.begin(), out.size()), in)
        .transform_error(sb::to_device_error);
  }
  Bus& bus_;
  Delay& delay_;
};
// guide: end

// guide: chip
struct w25q final : sb::sim::spi_target {
  const sb::sim::clock& clock;
  std::uint64_t erase_us = 45'000; // how long an erase takes
  std::uint64_t busy_until = 0;
  std::vector<std::uint8_t> in; // the bytes since the chip select went low

  explicit w25q(const sb::sim::clock& c) : clock(c) {}
  void select(const sb::spi_config&) noexcept override { in.clear(); }
  std::uint8_t exchange(std::uint8_t byte) noexcept override {
    in.push_back(byte);
    if (in[0] == 0x9f && in.size() == 2)
      return 0xef; // the maker, right after the command
    return in[0] == 0x05 && clock.now_us() < busy_until ? 1 : 0;
  }
  void deselect() noexcept override { // an erase starts when the chip select goes high
    if (in.size() == 4 && in[0] == 0x20)
      busy_until = clock.now_us() + erase_us;
  }
};
// guide: end

// guide: say
const char* say(const sb::result<void>& done) {
  if (done)
    return "erased";
  switch (done.error()) {
  case sb::device_error::wrong_id:
    return "no W25Q there";
  case sb::device_error::not_ready:
    return "still busy";
  default:
    return "the bus failed";
  }
}
// guide: end

void try_erase(const char* what, auto& chip, const sb::sim::clock& clock) {
  const std::uint64_t start = clock.now_us();
  const auto done = chip.probe().and_then([&] { return chip.erase(0x1000); });
  std::printf("%-20s %s, after %llu ms\n", what, say(done),
              static_cast<unsigned long long>((clock.now_us() - start) / 1000));
}

int main() {
  // guide: bench
  sb::sim::clock clock;           // also the delay: a wait moves it on
  sb::sim::spi_controller<2> bus; // two chip selects
  w25q part(clock);
  bus.attach(0, part);

  sb::spi_device wires(bus, {.chip_select = 0, .mode = sb::spi_mode::mode0, .max_hz = 50'000'000});
  flash chip(wires, clock);
  try_erase("healthy:", chip, clock);

  part.erase_us = 10'000'000;
  try_erase("worn out:", chip, clock);
  part.erase_us = 45'000;

  sb::spi_device no_wires(bus, {.chip_select = 1, .max_hz = 50'000'000});
  flash absent(no_wires, clock);
  try_erase("not there:", absent, clock);
  // guide: end

  // guide: faults
  for (std::uint64_t nth = 0; nth < 4; ++nth) {
    clock.advance(1'000'000); // whatever ran before is over
    bus.inject({.transaction = bus.transactions() + nth, .error = sb::bus_error::timeout});
    char what[32];
    std::snprintf(what, sizeof what, "transfer %llu fails:", static_cast<unsigned long long>(nth));
    try_erase(what, chip, clock);
  }
  // guide: end
}
