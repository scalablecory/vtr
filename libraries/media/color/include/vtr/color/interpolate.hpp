// Interpolation (decision 0033). Component-wise in rectangular spaces; in polar spaces
// the hue follows one of CSS Color 4's arcs (section 12.4). Which space to interpolate
// in is the caller's choice: mixing in srgb, srgb_linear and oklab gives three different
// gradients, all legitimate.
#pragma once

#include <vtr/color/space.hpp>

namespace vtr::color {

enum class hue_arc { shorter, longer, increasing, decreasing };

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
  const auto wrap = [](double h) {
    if (!fmath::isfinite(h))
      return h;
    h -= 360 * static_cast<double>(static_cast<long long>(h / 360));
    return h < 0 ? h + 360 : h;
  };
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
