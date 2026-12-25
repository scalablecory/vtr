// How long a filter needs until it sounds as if it had been running all along: for a program
// that exchanges one filter for another, and lets the new one run unheard first.
//
//   const double frames = settled_times * time_constant(filters);
//
// A filter that starts from silence is wrong by what the sound before it would have left in
// it. That dies away by 1/e in each time constant. After seven of them it is within a
// thousandth of the sound's peak, which `audio`'s tests hold for its chains.
#pragma once
#include <algorithm>
#include <span>
#include <vtr/fmath/fmath.hpp>
#include <vtr/signal_filter/section.hpp>

namespace vtr::signal_filter {
// How many time constants make a filter settled.
inline constexpr double settled_times = 7;

// How many frames the slowest of the sections takes to fall to 1/e: 0 for sections that
// remember nothing. The sections are ones that `validate` accepts; infinity for one that is
// so near to growing without end that rounding does not tell.
[[nodiscard]] inline double time_constant(std::span<const section_coefficients> sections) noexcept {
  double radius = 0; // of the pole that is farthest out
  for (const auto& one : sections) {
    const double under = one.a1 * one.a1 - 4 * one.a2;
    radius = std::max(radius, under < 0 ? fmath::sqrt(one.a2)
                                        : (fmath::fabs(one.a1) + fmath::sqrt(under)) / 2);
  }
  if (radius >= 1) // so near to it that rounding says 1, as with a q of 1e-9
    return fmath::inf;
  return radius > 0 ? -1 / fmath::log(radius) : 0;
}
} // namespace vtr::signal_filter
