// How strong a color can be: the largest chroma an RGB space shows at one lightness and hue
// of Oklch. It draws the edge of a color picker (one call for each row or column, not a
// gamut_map for each pixel), and picks the strongest chroma a set of hues has in common.
//
//   const double most = max_chroma<srgb>(0.7, 145);   // L 0.7, a green: 0.220
#pragma once

#include <vtr/color/convert.hpp>

namespace vtr::color {

namespace detail {
template <rgb_definition D>
constexpr bool shows(double lightness, double a, double b) noexcept {
  constexpr double slack = 1e-6; // rounding leaves white this close to 1
  const auto light = convert<rgb_linear<D>>(color<oklab, double>{lightness, a, b});
  for (const double v : light.c)
    if (!(v >= -slack && v <= 1 + slack))
      return false;
  return true;
}
} // namespace detail

// The chroma at which the color leaves S's gamut on the way out from grey, to within 1e-5
// (never outside by more than rounding). 0 when the grey itself is outside: lightness below
// 0 or above 1, or NaN. S is an SDR space under D65 (srgb, display_p3, rec2020).
//
// Everything up to that chroma is in the gamut; a stronger color can be too, near blue, where
// the edge bends in: at the lightness and hue of #0000ff (chroma 0.313) it is 0.266.
template <rgb_space S>
  requires convertible<oklab, S> && (rgb_max<S> == 1.0)
[[nodiscard]] constexpr double max_chroma(double lightness, double hue_degrees) noexcept {
  using D = typename S::definition;
  const double angle = hue_degrees / detail::degrees_per_radian;
  const double a = fmath::cos(angle), b = fmath::sin(angle);
  if (!detail::shows<D>(lightness, 0, 0))
    return 0;
  // The edge is found from inside in steps, then halved: near blue the gamut bends in, and
  // a halving from far outside could settle on a second crossing.
  constexpr double step = 0.04, farthest = 0.6, precision = 1e-5;
  double inside = 0, outside = step;
  while (outside < farthest && detail::shows<D>(lightness, a * outside, b * outside)) {
    inside = outside;
    outside += step;
  }
  while (outside - inside > precision) {
    const double middle = (inside + outside) / 2;
    if (detail::shows<D>(lightness, a * middle, b * middle))
      inside = middle;
    else
      outside = middle;
  }
  return inside;
}

} // namespace vtr::color
