// The filter of the resampler: a sinc under a Kaiser window, which every pair of rates shares.
//
// It reaches 112 samples of the lower rate to each side, so 224 of them have a weight in any
// place. The table has those weights for 64 places between two samples; between two of these
// a cubic curve through four rows gives them (Lagrange). With a beta of 14.6 what the window
// lets through beside the pitches of the sound is below -140 dB, and the middle of the slope
// is 4.14 % under half of the lower rate, so that the slope ends there.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace vtr::signal_resample {
namespace detail {
inline constexpr std::uint32_t reach = 112, taps = 2 * reach, places = 64;
using filter_row = std::array<float, taps>;
} // namespace detail

// 60 KB of constants, in a source file of their own: only a program that converts a sample rate
// links them, and a map of the program shows them by this name. Row p + 1 is for the place p of
// `places`, from -1 to `places` + 1: the weights of the samples at -111 to 112 from the one
// before the place.
extern const std::array<detail::filter_row, detail::places + 3> resampler_filter_table;

namespace detail {
// The weights for the place `part`, 0 to below 1, between two samples: worked out in `room`, or
// a row of the table where the place is a row's own. There the curve gives that row, bit for
// bit. Between two rates of which one is 2, 4 or 8 times the other every place is such a one.
inline const filter_row& weights(double part, filter_row& room) noexcept {
  const double at = part * static_cast<double>(places);
  const auto row = static_cast<std::size_t>(at);
  const auto f = static_cast<float>(at - static_cast<double>(row));
  if (f == 0)
    return resampler_filter_table[row + 1];
  const float a = -f * (f - 1) * (f - 2) / 6, b = (f + 1) * (f - 1) * (f - 2) / 2,
              c = -(f + 1) * f * (f - 2) / 2, d = (f + 1) * f * (f - 1) / 6;
  const filter_row &r0 = resampler_filter_table[row], &r1 = resampler_filter_table[row + 1],
                   &r2 = resampler_filter_table[row + 2], &r3 = resampler_filter_table[row + 3];
  for (std::size_t i = 0; i < taps; ++i)
    room[i] = a * r0[i] + b * r1[i] + c * r2[i] + d * r3[i];
  return room;
}
} // namespace detail
} // namespace vtr::signal_resample
