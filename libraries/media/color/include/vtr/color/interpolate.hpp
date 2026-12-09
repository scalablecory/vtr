// Interpolation (decision 0033). Component-wise in rectangular spaces; in polar spaces
// the hue follows one of CSS Color 4's arcs (section 12.4). Which space to interpolate
// in is the caller's choice: mixing in srgb, srgb_linear and oklab gives three different
// gradients, all legitimate.
#pragma once

#include <vtr/color/space.hpp>

namespace vtr::color {

enum class hue_arc { shorter, longer, increasing, decreasing };

namespace detail {
// h mod 360 in [0, 360) for any finite h, exactly (each subtraction of 360 2^k from a
// value in [360 2^k, 360 2^(k+1)) is exact); non-finite h is returned as it is. At most
// about 1020 halvings for the largest doubles.
constexpr double wrap_degrees(double h) noexcept {
  if (!fmath::isfinite(h))
    return h;
  double r = fmath::fabs(h);
  if (r >= 360) {
    double m = 360;
    while (m <= r / 2)
      m *= 2;
    for (; r >= 360; m /= 2)
      if (r >= m)
        r -= m;
  }
  if (h < 0 && r != 0)
    r = 360 - r;
  return r >= 360 ? 0 : r; // 360 - tiny rounds to 360
}
} // namespace detail

template <color_space S, class T>
  requires(!polar_space<S>)
[[nodiscard]] constexpr color<S, T> mix(const color<S, T>& a, const color<S, T>& b,
                                        double t) noexcept {
  color<S, T> r{};
  for (int i = 0; i < 3; ++i)
    r[i] = static_cast<T>(a[i] + (double{b[i]} - a[i]) * t);
  return r;
}

// A NaN hue is a missing one (CSS's `none`): the other color's hue is used.
template <polar_space S, class T>
[[nodiscard]] constexpr color<S, T> mix(const color<S, T>& a, const color<S, T>& b, double t,
                                        hue_arc arc = hue_arc::shorter) noexcept {
  double h1 = a[2], h2 = b[2];
  if (fmath::isnan(h1))
    h1 = h2;
  if (fmath::isnan(h2))
    h2 = h1;
  // Bring both into [0, 360) first; the arc rules assume it.
  const auto wrap = [](double h) { return detail::wrap_degrees(h); };
  h1 = wrap(h1);
  h2 = wrap(h2);
  const double d = h2 - h1;
  switch (arc) {
  case hue_arc::shorter:
    if (d > 180)
      h1 += 360;
    else if (d < -180)
      h2 += 360;
    break;
  case hue_arc::longer:
    if (d > 0 && d < 180)
      h1 += 360;
    else if (d > -180 && d <= 0)
      h2 += 360;
    break;
  case hue_arc::increasing:
    if (d < 0)
      h2 += 360;
    break;
  case hue_arc::decreasing:
    if (d > 0)
      h1 += 360;
    break;
  }
  double h = wrap(h1 + (h2 - h1) * t);
  if (h >= 360)
    h -= 360;
  return {{static_cast<T>(a[0] + (double{b[0]} - a[0]) * t),
           static_cast<T>(a[1] + (double{b[1]} - a[1]) * t), static_cast<T>(h)}};
}

} // namespace vtr::color
