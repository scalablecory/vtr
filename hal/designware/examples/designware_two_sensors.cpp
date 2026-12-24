// Two thermometers on one bus, asked at the same time, once a minute. The one in the cellar
// has just been plugged in.
#include "designware_freezer.hpp"

#include <array>
#include <cstdio>
#include <span>
#include <vtr/coro/when_all.hpp>
#include <vtr/designware/i2c.hpp>
#include <vtr/designware/testing/drive.hpp>
#include <vtr/designware/testing/i2c_model.hpp>

namespace designware = vtr::designware;
namespace i2c = vtr::i2c;
using designware::testing::i2c_model;

struct tmp117 final : i2c::sim::target {
  int steps;
  int sent = 0;
  explicit tmp117(int now) : steps(now) {}
  bool start(bool) noexcept override { return true; }
  bool write(std::uint8_t reg) noexcept override {
    sent = 0;
    return reg == 0;
  }
  std::uint8_t read(bool) noexcept override {
    return static_cast<std::uint8_t>(sent++ == 0 ? steps >> 8 : steps);
  }
};

// guide: both
vtr::task<void> show(const char* where, i2c::device auto& sensor, vtr::lease buffer) {
  const auto now = co_await freezer::ask(sensor, std::move(buffer));
  if (now)
    std::printf("  %s: %.2f C\n", where, *now);
  else
    std::printf("  %s: %s\n", where, now.error());
}

// Asks both at once. Each transfer has a buffer of its own until it ends.
vtr::task<void> show_both(i2c::device auto& freezer, i2c::device auto& cellar,
                          std::array<std::byte, 6>& storage) {
  const std::span<std::byte> bytes(storage);
  co_await vtr::when_all(show("freezer", freezer, vtr::lease::borrow(bytes.first(3))),
                         show("cellar", cellar, vtr::lease::borrow(bytes.last(3))));
}
// guide: end

int main() {
  std::array<std::byte, 6> storage;
  i2c_model block;
  tmp117 cold(-2336), cool(-32768); // the second has not measured yet
  block.connect(0x48, cold);
  block.connect(0x49, cool);
  designware::i2c_controller bus(i2c_model::bus(block), block.clock, {.clock_hz = 200'000'000},
                                 i2c_model::lines{&block});
  if (!bus.start())
    return 1;
  // guide: rounds
  auto freezer = bus.attach({.address = i2c::address::seven(0x48), .max_hz = 400'000});
  auto cellar = bus.attach({.address = i2c::address::seven(0x49), .max_hz = 400'000});
  if (!freezer || !cellar)
    return 1;
  for (int minute = 0; minute < 3; ++minute) {
    std::printf("minute %d\n", minute);
    const auto next = block.clock.now() + vtr::time::seconds(60);
    block.set_sda_hold(minute == 1 ? -1 : 0); // in minute 1 something holds the data wire
    designware::testing::drive(bus, block, show_both(*freezer, *cellar, storage));
    cool.steps = 1552;      // it has measured: 12.125 degrees
    block.advance_to(next); // nothing to do until then
  }
  std::printf("transfers that met a held wire: %d\n", static_cast<int>(bus.stats().recoveries));
  // guide: end
}
