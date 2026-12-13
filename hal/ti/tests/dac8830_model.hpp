// Register model of the DAC8830 (SLAS449D), written from its datasheet, for the driver tests,
// the example and the GPSDO HAT's twin: a byte-level target on the simulated SPI bus of
// vtr/serial_bus/sim.hpp.
//
// Modelled: the 16-bit shift register clocked while CS is low; CS rising moves it into the
// DAC latch, whatever it holds: a word cut short leaves old bits in it ("if less than 16
// are loaded, bits will remain from the previous word"). No MISO: reads float high.
// Not modelled: the analog output's settling, glitch and noise; LDAC (the part has none).
// What the driver did is counted: a word in another SPI mode, a clock over 50 MHz, a
// word of other than 16 bits.
#pragma once

#include <cstdint>
#include <vtr/serial_bus/sim.hpp>

namespace vtr::ti::model {

class dac8830_model final : public serial_bus::sim::spi_target {
public:
  void select(const serial_bus::spi_config& c) noexcept override {
    if (c.mode != serial_bus::spi_mode::mode0)
      ++wrong_mode;
    if (c.max_hz > 50'000'000)
      ++too_fast;
    bits_ = 0;
  }
  std::uint8_t exchange(std::uint8_t mosi) noexcept override {
    shift_ = static_cast<std::uint16_t>(shift_ << 8 | mosi);
    bits_ += 8;
    return 0xFF;
  }
  void deselect() noexcept override {
    if (bits_ != 16)
      ++odd_words;
    latch = shift_;
    ++updates;
  }
  // The output, for a reference voltage.
  [[nodiscard]] double volts(double vref) const noexcept { return vref * latch / 65536.0; }

  std::uint16_t latch = 0; // power-on: zero code
  // Latch updates (CS rising), and the driver's mistakes counted by select and deselect.
  std::uint64_t updates = 0, wrong_mode = 0, too_fast = 0, odd_words = 0;

private:
  std::uint16_t shift_ = 0xA5C3; // undefined at power-up
  unsigned bits_ = 0;            // clocked in since CS fell
};

} // namespace vtr::ti::model
