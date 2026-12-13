// The TI DAC8830: a 16-bit, unbuffered, voltage-output DAC with a write-only SPI port
// (datasheet SLAS449D). One 16-bit word, MSB first, framed by CS; the rising edge of CS
// moves the shift register into the DAC latch and the output changes at once. There is no
// MISO, so nothing can be read back: the driver keeps the code it last wrote, and forgets
// it when a write fails (a word cut short leaves the latch holding a mix of the old and new
// bits, SLAS449D "Serial Interface"), so the caller knows the output must be rewritten.
//
// The bus binding must be SPI mode 0 (SDI latched on SCLK's rising edge), at most 50 MHz
// (`spi_mode_required`, `max_hz`). Power-up: the latch holds code 0 (0 V) and the shift
// register is undefined; at least 10 us after VDD rises before the first CS (the
// composition's power sequence, not this driver's).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vtr/serial_bus/serial_bus.hpp>

namespace vtr::ti::dac8830 {

inline constexpr serial_bus::spi_mode spi_mode_required = serial_bus::spi_mode::mode0;
inline constexpr std::uint32_t max_hz = 50'000'000;

// The output for a code: VREF x code / 65536 (unipolar, SLAS449D "Output Range").
constexpr double volts(std::uint16_t code, double vref) noexcept {
  return vref * static_cast<double>(code) / 65536.0;
}

template <serial_bus::spi_endpoint Spi>
class dac {
public:
  constexpr explicit dac(Spi& spi) noexcept : spi_(&spi) {}

  // Loads `code` into the DAC latch: one transfer of two bytes.
  serial_bus::result<void> write(std::uint16_t code) noexcept {
    const std::array<std::uint8_t, 2> w{static_cast<std::uint8_t>(code >> 8),
                                        static_cast<std::uint8_t>(code)};
    known_ = false;
    const auto r = spi_->transfer(w, {});
    if (!r) {
      ++failures_;
      return std::unexpected(serial_bus::to_device_error(r.error()));
    }
    code_ = code;
    known_ = true;
    ++writes_;
    return {};
  }

  // The code the output holds, if known: the last code written without an error since
  // construction (the power-on code 0 is not assumed: the composition may construct the
  // driver after the DAC was written by an earlier stage).
  [[nodiscard]] constexpr std::optional<std::uint16_t> code() const noexcept {
    return known_ ? std::optional<std::uint16_t>(code_) : std::nullopt;
  }
  [[nodiscard]] constexpr std::uint64_t writes() const noexcept { return writes_; }
  [[nodiscard]] constexpr std::uint64_t failures() const noexcept { return failures_; }

private:
  Spi* spi_;
  std::uint16_t code_ = 0;
  bool known_ = false;
  std::uint64_t writes_ = 0, failures_ = 0;
};

} // namespace vtr::ti::dac8830
