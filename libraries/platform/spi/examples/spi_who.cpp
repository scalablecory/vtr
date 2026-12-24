// Asks a simulated flash chip who it is, and then with a bus that fails.
#include "spi_who.hpp"

#include <array>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/spi/sim.hpp>

namespace spi = vtr::spi;

// guide: chip
struct flash final : spi::sim::target {
  std::array<std::uint8_t, 4> answer{0xff, 0xef, 0x40, 0x14}; // to the command, then after it
  std::size_t at = 0;
  bool asked = false;
  void select(const spi::device_config&, std::uint32_t) noexcept override { at = 0; }
  std::uint32_t exchange(std::uint32_t byte) noexcept override {
    if (at == 0)
      asked = byte == 0x9f;
    return asked && at < answer.size() ? answer[at++] : 0xff;
  }
};
// guide: end

vtr::task<void> show(spi::device auto& chip, vtr::lease buffer) {
  const auto found = co_await who::who_is_there(chip, std::move(buffer));
  if (!found)
    std::puts(found.error() == spi::error::timeout ? "the controller does not finish"
                                                   : "the bus failed");
  else if (const auto [maker, kind, size] = *found; maker == 0)
    std::puts("nobody there");
  else
    std::printf("maker %02x, kind %02x, size %u\n", maker, kind, size);
}

int main() {
  std::array<std::byte, 4> storage;
  spi::sim::controller<1> bus;
  flash part;
  bus.connect(0, &part);
  auto chip = bus.attach({.chip_select = 0, .max_hz = 10'000'000});
  if (!chip)
    return 1;
  const auto ask = [&] {
    vtr::start_detached(show(*chip, vtr::lease::borrow(storage)));
    while (bus.in_flight() != 0)
      if (!bus.poll())
        bus.advance_to(bus.next_due());
  };
  // guide: faults
  ask();
  bus.fail_next(spi::error::fault, 2); // after two bytes
  ask();
  bus.stick_miso(false); // the line that the chip answers on has a short to ground
  ask();
  bus.unstick_miso();
  bus.connect(0, nullptr); // no chip
  ask();

  bus.stall = true; // the controller stops
  const auto before = bus.now();
  ask();
  std::printf("after %lld ms\n", static_cast<long long>((bus.now() - before).ns / 1'000'000));
  // guide: end
}
