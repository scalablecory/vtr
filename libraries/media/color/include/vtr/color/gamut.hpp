// Lossy operations on RGB gamuts (decision 0033): never part of conversion, always named.
#pragma once

#include <vtr/color/convert.hpp>
#include <vtr/color/difference.hpp>

namespace vtr::color {

// Every channel within the unit cube (NaN is not).
template <rgb_space S, class T>
[[nodiscard]] constexpr bool in_gamut(const color<S, T>& c) noexcept {
  for (const T v : c.c)
    if (!(v >= 0 && v <= 1))
      return false;
  return true;
}

// Clamps each channel to [0, 1]; NaN becomes 0. Changes hue and lightness of colors far
// outside the gamut; gamut_map preserves them better.
template <rgb_space S, class T>
[[nodiscard]] constexpr color<S, T> clip(color<S, T> c) noexcept {
  for (T& v : c.c)
    v = v >= 1 ? T{1} : (v > 0 ? v : T{0});
  return c;
}

// The bound on gamut_map's chroma search; it needs about 13 halvings for chroma 0.5 and
// stops at this many for inputs that never converge (infinite or NaN chroma).
inline constexpr int gamut_map_max_steps = 64;

// CSS Color 4 (section 13.2, "binary search gamut mapping with local MINDE"): keeps
// Oklch lightness and hue, reduces chroma until clipping the result moves it less than
// a just noticeable difference (deltaEOK 0.02). Lightness at or above 1 gives white, at
// or below 0 black. In-gamut colors are returned converted and unchanged.
template <rgb_space Dst, class Src, class T>
  requires convertible<Src, oklch> && convertible<oklch, Dst>
[[nodiscard]] constexpr color<Dst, T> gamut_map(const color<Src, T>& origin) noexcept {
  using D = color<Dst, double>;
  const color<oklch, double> o = convert<oklch>(color_cast<double>(origin));
  if (o[0] >= 1)
    return {{T{1}, T{1}, T{1}}};
  if (o[0] <= 0)
    return {{T{0}, T{0}, T{0}}};
  const D direct = convert<Dst>(o);
  if (in_gamut(direct))
    return color_cast<T>(direct);
  constexpr double jnd = 0.02;
  constexpr double epsilon = 0.0001;
  const auto miss = [](const color<oklch, double>& current, const D& clipped) {
    return delta_e_ok(convert<oklab>(clipped), convert<oklab>(current));
  };
  color<oklch, double> current = o;
  D clipped = clip(direct);
  if (miss(current, clipped) < jnd)
    return color_cast<T>(clipped);
  double min = 0, max = o[1];
  bool min_in_gamut = true;
  for (int step = 0; step < gamut_map_max_steps && max - min > epsilon; ++step) {
    const double chroma = (min + max) / 2;
    current[1] = chroma;
    const D candidate = convert<Dst>(current);
    if (min_in_gamut && in_gamut(candidate)) {
      min = chroma;
      continue;
    }
    clipped = clip(candidate);
    const double e = miss(current, clipped);
    if (e < jnd) {
      if (jnd - e < epsilon)
        return color_cast<T>(clipped);
      min_in_gamut = false;
      min = chroma;
    } else {
      max = chroma;
    }
  }
  return color_cast<T>(clipped);
}

} // namespace vtr::color
