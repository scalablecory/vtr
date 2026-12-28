// What lies at a simulated Pico 2's analogue pins, and how warm its chip is (decision 0276). For
// sim_pico.hpp. Not for images.
#pragma once

#include <cstdint>
#include <vtr/rp2350/adc.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/testing/adc_model.hpp>
#include <vtr/rp2350/testing/models.hpp>

namespace vtr::pico2::testing {

// The converter with the board's reference: 3.3 V less what flows through 201 Ohm (the Pico 2's
// data sheet, 5.3), 150 microamperes for the converter, and 40 more while the sensor is on (the
// RP2350's, 12.4.6).
class sim_adc {
public:
  rp2350::testing::adc_model model;
  unsigned digital = 0;   // conversions of a pin whose pad was not made analogue
  unsigned unclocked = 0; // accesses while clk_adc did not run at 48 MHz

  sim_adc() noexcept {
    model.cycles_per_access = 0; // the board's own time moves it
    model.reference_uv = 3'300'000 - 150 * 201;
    model.sensor_lowers_uv = 40 * 201;
    warm(27);
  }
  // The voltage at GPIO 26 to 29 from now on.
  void apply(unsigned pin, double volts) noexcept {
    model.input_uv[pin - rp2350::adc_first_pin] = static_cast<std::uint64_t>(volts * 1e6 + 0.5);
  }
  // The chip's temperature from now on, by the datasheet's typical sensor.
  void warm(double celsius) noexcept {
    model.input_uv[4] = static_cast<std::uint64_t>((0.706 - (celsius - 27) * 0.001721) * 1e6 + 0.5);
  }

  // Before a write to the block.
  void before(std::uint32_t offset, std::uint32_t value,
              const rp2350::testing::gpio_model& pins) noexcept {
    namespace r = rp2350::adc_regs;
    if (offset != r::cs || (value & (r::cs_start_once | r::cs_start_many)) == 0)
      return;
    const std::uint32_t input = (value & r::cs_ainsel_mask) >> r::cs_ainsel_shift;
    if (input >= 4)
      return;
    const std::uint32_t pad = pins.pad(rp2350::adc_first_pin + input);
    namespace g = rp2350::gpio_regs;
    if ((pad & (g::pad_ie | g::pad_pue | g::pad_pde | g::pad_iso)) != 0 || (pad & g::pad_od) == 0)
      ++digital;
  }
  [[nodiscard]] unsigned faults() const noexcept {
    return model.registers.faults() + model.unmodelled + model.started_busy + digital + unclocked;
  }
};

} // namespace vtr::pico2::testing
