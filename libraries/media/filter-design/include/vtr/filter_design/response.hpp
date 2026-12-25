// What a filter does to each pitch, for a curve on a screen or a check (decision 0247
// item 8). Pure functions, for any number of sections one after the other.
#pragma once
#include <span>
#include <vtr/filter_design/design.hpp>

namespace vtr::filter_design {
// How much louder a steady tone of `hz` comes out, in decibels, once the filter has
// settled; negative for quieter, and minus infinity for a tone that is taken away
// whole. Above half of `rate` the curve repeats itself, mirrored. A `rate` that is not
// above 0 gives no number (NaN).
inline double response_db(std::span<const section> sections, double rate, double hz) noexcept {
  if (!(rate > 0))
    return std::numeric_limits<double>::quiet_NaN();
  const double half = fmath::pi * (hz / rate), s = fmath::sin(half), across = fmath::sin(2 * half);
  // |c0 + c1 z + c2 z^2|^2 on the unit circle, turned by one sample so that the terms that
  // cancel at a deep pitch are added before the angle comes in.
  const auto power = [&](double c0, double c1, double c2) {
    const double along = ((c0 + c1) + c2) - 2 * (c0 + c2) * s * s, side = (c0 - c2) * across;
    return along * along + side * side;
  };
  double sum = 0;
  for (const section& one : sections)
    sum += fmath::log(power(one.b0, one.b1, one.b2)) - fmath::log(power(1, one.a1, one.a2));
  return sum * 4.3429448190325182765; // 10 / ln 10
}
// The same for a single section.
inline double response_db(const section& one, double rate, double hz) noexcept {
  return response_db(std::span(&one, 1), rate, hz);
}
} // namespace vtr::filter_design
