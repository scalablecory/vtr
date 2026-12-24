// Reads a text from a flash chip on the SPI block, first with the block's own chip select and
// then with a pin as chip select.
#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>
#include <vtr/designware/ssi.hpp>
#include <vtr/designware/testing/drive.hpp> // the models: only this file needs them
#include <vtr/designware/testing/ssi_model.hpp>

namespace designware = vtr::designware;
namespace spi = vtr::spi;
using designware::testing::ssi_model;

// The bench: a flash chip that takes a read command and an address, then sends what it holds.
constexpr std::string_view holds = "The freezer is in the cellar. The key to the cellar is in the "
                                   "kitchen, behind the clock that does not work.";
struct flash final : spi::sim::target {
  std::size_t at = 0; // bytes since the select went down
  void select(const spi::device_config&, std::uint32_t) noexcept override { at = 0; }
  std::uint32_t exchange(std::uint32_t) noexcept override {
    const std::size_t byte = at++;
    return byte >= 4 && byte - 4 < holds.size() ? static_cast<unsigned char>(holds[byte - 4])
                                                : 0xffu;
  }
};

// guide: read
// Reads `size` bytes from the chip's start. A flash chip begins anew each time that its select
// goes up, so command, address and answer have to be one transfer.
vtr::task<void> show_text(spi::device auto& chip, std::uint32_t size, vtr::lease buffer) {
  constexpr std::array<std::byte, 4> command{std::byte{0x03}}; // read, from address 0
  std::ranges::copy(command, buffer.append(4 + size).begin());
  const auto done = co_await chip.transfer(std::move(buffer), spi::message::write_read(4, size));
  if (!done.status) {
    std::puts(done.status.error() == spi::error::unsupported ? "  too long for this select"
                                                             : "  the bus failed");
    co_return;
  }
  const auto text = done.buffer.bytes().subspan(4);
  std::printf("  %.*s\n", static_cast<int>(text.size()),
              reinterpret_cast<const char*>(text.data()));
}
// guide: end

// guide: pin
// A chip select that the program moves. On a board, drive() writes to a pin.
struct pin_select {
  ssi_model* block;
  std::uint32_t count() const noexcept { return 1; }
  void drive(std::uint32_t select, bool high) noexcept { block->drive_cs(select, high); }
};
// guide: end

int main() {
  std::array<std::byte, 128> storage; // outlives the bus that writes to it
  ssi_model block;
  flash part;
  const auto read = [&](auto& bus, std::uint32_t size) {
    auto chip = bus.attach({.chip_select = 0, .max_hz = 10'000'000});
    if (chip)
      drive(bus, block, show_text(*chip, size, vtr::lease::borrow(storage)));
  };

  // guide: selects
  std::puts("the block's own select:");
  block.connect_native(0, part);
  designware::ssi_controller own(ssi_model::bus(block), block.clock,
                                 {.clock_hz = 200'000'000, .native_selects = 1});
  if (!own.start())
    return 1;
  read(own, 28);
  read(own, 107);

  std::puts("a pin:");
  block.connect_gpio(0, part);
  designware::ssi_controller bus(ssi_model::bus(block), block.clock, {.clock_hz = 200'000'000},
                                 pin_select{&block});
  if (!bus.start())
    return 1;
  read(bus, 107);
  // guide: end
}
