// An SPI controller made of four ordinary pins, for a board whose SPI block has no driver.
#include <array>
#include <cstdio>
#include <vtr/serial_bus/serial_bus.hpp>

namespace sb = vtr::serial_bus;

// guide: controller
// Drives a bus by hand, in mode 0. `Pins` is the board's: it sets three pins and reads one.
template <class Pins>
class pin_spi {
public:
  explicit pin_spi(Pins& pins) : pins_(pins) {}

  sb::bus_result<void> transfer(const sb::spi_config& chip, std::span<const std::uint8_t> out,
                                std::span<std::uint8_t> in) noexcept {
    if (chip.mode != sb::spi_mode::mode0 || chip.chip_select != 0)
      return std::unexpected(sb::bus_error::fault); // what these pins cannot do
    pins_.select(false);                            // low: this chip is meant
    for (const std::uint8_t byte : out)
      exchange(byte);
    for (std::uint8_t& byte : in)
      byte = exchange(0x00);
    pins_.select(true);
    return {};
  }

private:
  std::uint8_t exchange(std::uint8_t out) noexcept {
    unsigned in = 0;
    for (int bit = 7; bit >= 0; --bit) {
      pins_.data((out >> bit & 1) != 0);
      pins_.clock(true); // both sides read their line now
      in = in << 1 | (pins_.answer() ? 1u : 0u);
      pins_.clock(false);
    }
    return static_cast<std::uint8_t>(in);
  }
  Pins& pins_;
};
// guide: end

// The bench: the pins, with a chip on them that answers any command with its identity.
struct bench_pins {
  int clocks = 0;
  void select(bool) noexcept { clocks = 0; }
  void data(bool) noexcept {}
  void clock(bool high) noexcept { clocks += high ? 1 : 0; }
  bool answer() const noexcept { return (0x00ef4018u >> (32 - clocks) & 1) != 0; }
};

int main() {
  bench_pins pins;
  // guide: use
  pin_spi bus(pins);
  sb::spi_device flash(bus, {.chip_select = 0, .mode = sb::spi_mode::mode0, .max_hz = 1'000'000});
  const std::array<std::uint8_t, 1> who_are_you{0x9f};
  std::array<std::uint8_t, 3> id{};
  if (flash.transfer(who_are_you, id))
    std::printf("maker %02x, part %02x%02x\n", id[0], id[1], id[2]);
  // guide: end

  sb::spi_device other(bus, {.chip_select = 0, .mode = sb::spi_mode::mode3});
  std::puts(other.transfer(who_are_you, id) ? "mode 3 works" : "mode 3 is refused");
}
