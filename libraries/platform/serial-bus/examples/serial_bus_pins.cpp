// An SPI controller made of four ordinary pins, for a board whose SPI block has no driver.
#include <array>
#include <cstdio>
#include <vtr/serial_bus/serial_bus.hpp>

namespace sb = vtr::serial_bus;

// guide: controller
// Drives a bus by hand, in mode 0, for one chip. `Pins` is the board's: it sets three pins,
// reads one, and its `pause` lasts half a period of the clock that the chip can take.
template <class Pins>
class pin_spi {
public:
  explicit pin_spi(Pins& pins) : pins_(pins) {
    pins_.select(true); // high: no chip is meant
    pins_.clock(false);
  }

  sb::bus_result<void> transfer(const sb::spi_config& chip, std::span<const std::uint8_t> out,
                                std::span<std::uint8_t> in) noexcept {
    if (chip.mode != sb::spi_mode::mode0 || chip.chip_select != 0)
      return std::unexpected(sb::bus_error::fault); // what these pins cannot do
    pins_.select(false);
    for (const std::uint8_t byte : out)
      exchange(byte);
    for (std::uint8_t& byte : in)
      byte = exchange(0x00);
    pins_.pause();
    pins_.select(true);
    pins_.pause();
    return {};
  }

private:
  std::uint8_t exchange(std::uint8_t out) noexcept {
    unsigned in = 0;
    for (int bit = 7; bit >= 0; --bit) {
      pins_.data((out >> bit & 1) != 0);
      pins_.pause();
      pins_.clock(true); // each side reads its line now
      in = in << 1 | (pins_.answer() ? 1u : 0u);
      pins_.pause();
      pins_.clock(false);
    }
    return static_cast<std::uint8_t>(in);
  }
  Pins& pins_;
};
// guide: end

// The bench: the pins, with a chip on them that shifts a command in and, when it was 0x9f, its
// identity out. It answers ones to anything else, and when the clock did not rest low.
struct bench_pins {
  bool selected = false, high = false, rested_low = false, line = false;
  int clocks = 0;
  unsigned command = 0;
  void select(bool level) noexcept {
    selected = !level;
    rested_low = !high;
    clocks = 0;
    command = 0;
  }
  void data(bool level) noexcept { line = level; }
  void clock(bool level) noexcept {
    if (selected && level && !high && clocks++ < 8)
      command = command << 1 | (line ? 1u : 0u);
    high = level;
  }
  bool answer() const noexcept {
    const bool known = selected && rested_low && command == 0x9f && clocks > 8 && clocks <= 32;
    return !known || (0x00ef'4018u >> (32 - clocks) & 1) != 0;
  }
  void pause() noexcept {}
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
}
