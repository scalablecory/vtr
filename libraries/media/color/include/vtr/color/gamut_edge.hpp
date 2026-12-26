// How strong a color can be: the chroma at which the way out from grey first leaves an RGB
// space, at one lightness and hue of Oklch. It draws the edge of a color picker (one call for
// each row or column, not a gamut_map for each pixel), and picks the strongest chroma a set of
// hues has in common.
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
//
// `enough` is a chroma to stop at, and the most that is returned: a caller that wants no more
// than 0.13 has the answer sooner when all of it is there. No RGB space reaches the usual one.
template <rgb_space S>
  requires convertible<oklab, S> && (rgb_max<S> == 1.0)
[[nodiscard]] constexpr double max_chroma(double lightness, double hue_degrees,
                                          double enough = 0.6) noexcept {
  using D = typename S::definition;
  if (!(enough > 0) || !detail::shows<D>(lightness, 0, 0))
    return 0;
  const double angle = hue_degrees / detail::degrees_per_radian;
  const double a = fmath::cos(angle), b = fmath::sin(angle);
  // The edge is found from inside in steps, then halved: near blue the gamut bends in, and
  // a halving from far outside could settle on a second crossing.
  constexpr double step = 0.04, precision = 1e-5;
  double inside = 0, outside = step < enough ? step : enough;
  while (detail::shows<D>(lightness, a * outside, b * outside)) {
    if (outside == enough)
      return enough;
    inside = outside;
    outside = outside + step < enough ? outside + step : enough;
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
