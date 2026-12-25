// Reads the temperature sensors of three rooms on one simulated I2C bus, all at once.
#include <cstdio>
#include <vtr/core/bytes.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace i2c = vtr::i2c;

// Shows one room. The sensor, a TMP117, has its temperature in register 0, in steps of 1/128
// of a degree.
vtr::task<void> show_room(const char* room, i2c::chip auto& sensor) {
  const auto bytes = co_await i2c::read_register<2>(sensor, 0x00);
  if (!bytes) {
    std::printf("%s: %s\n", room, describe(bytes.error()));
    co_return;
  }
  const auto steps = vtr::from_be<std::int16_t>(*bytes);
  if (steps == -32768) // what the chip has until it has measured once
    std::printf("%s: not yet\n", room);
  else
    std::printf("%s: %.2f C\n", room, steps / 128.0);
}

vtr::task<void> show_all(auto& kitchen, auto& cellar, auto& freezer) {
  co_await vtr::when_all(show_room("kitchen", kitchen), show_room("cellar", cellar),
                         show_room("freezer", freezer));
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
  vtr::paged_buffer_pool<> buffers(16); // what travels on the wire; before the bus
  i2c::sim::controller<3> bus;          // room for three chips
  tmp117 warm(21.5), cold(-18.25);
  bus.connect(i2c::address::seven(0x48), warm);
  bus.connect(i2c::address::seven(0x4a), cold);

  auto kitchen = i2c::chip_at(bus, buffers, 0x48, 400'000);
  auto cellar = i2c::chip_at(bus, buffers, 0x49, 400'000);
  auto freezer = i2c::chip_at(bus, buffers, 0x4a, 400'000);
  if (!kitchen || !cellar || !freezer)
    return 1;

  vtr::exec::run(show_all(*kitchen, *cellar, *freezer), bus);
  std::printf("%lld us on the bus\n", static_cast<long long>(bus.now().ns / 1000));
}
