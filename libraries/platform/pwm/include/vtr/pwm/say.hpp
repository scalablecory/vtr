// Waveforms as people say them (decision 0243, item 9):
//
//   pwm::pulse(milliseconds(20), microseconds(1500))   // a servo in the middle
//   pwm::duty(25'000, 0.30)                            // a fan at 25 kHz, 30 % of it high
//   pwm::duty(440, 0.5)                                // a tone
//
// Each is enabled and not inverted. What is no waveform (a part over 1, a rate of 0, a pulse
// longer than its period) gives one that `apply` and `quantize` refuse with
// `invalid_argument`, so there is one place to look for the error.
#pragma once

#include <cstdint>
#include <vtr/pwm/pwm.hpp>
#include <vtr/time/time.hpp>

namespace vtr::pwm {

namespace detail {
// Longer active than its period: refused by quantize().
inline constexpr waveform no_waveform{.period_ns = 0, .duty_ns = 1, .enabled = true};
} // namespace detail

// Active for `width` of each `period`, which is at most 4.29 s.
[[nodiscard]] constexpr waveform pulse(time::duration period, time::duration width) noexcept {
  if (width.ns < 0 || period.ns < width.ns || period.ns > UINT32_MAX)
    return detail::no_waveform;
  return {.period_ns = static_cast<std::uint32_t>(period.ns),
          .duty_ns = static_cast<std::uint32_t>(width.ns),
          .enabled = true};
}

// `hertz` periods a second, each active for `part` of it, from 0 to 1. Rounded to whole
// nanoseconds. The slowest is one period in 4.29 s.
[[nodiscard]] constexpr waveform duty(double hertz, double part) noexcept {
  const double period = 1e9 / hertz;
  // As what has to hold, so that a NaN is refused as well.
  if (!(hertz > 0 && part >= 0 && part <= 1 && period <= UINT32_MAX))
    return detail::no_waveform;
  const auto whole = static_cast<std::uint32_t>(period + 0.5);
  return {.period_ns = whole,
          .duty_ns = static_cast<std::uint32_t>(whole * part + 0.5),
          .enabled = true};
}

} // namespace vtr::pwm
