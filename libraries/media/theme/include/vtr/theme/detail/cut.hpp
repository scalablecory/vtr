// How theme::fitted brings a tone into the gamut of a screen: the lightness and the hue stay,
// and the chroma is cut to what the gamut has there.
//
// Beside pure blue the way out from grey leaves sRGB, and Rec. 2020 too, and comes back to it
// over a gap that no eye sees (research/blue-edge-in-oklch.md). color::max_chroma stops before
// the gap, at 0.266 for the hue of #0000ff, which has 0.313 itself. So a tone that the gamut
// has is looked at first, and a cut that ends at such a gap goes on behind it.
#pragma once

#include <vtr/color/convert.hpp>
#include <vtr/color/difference.hpp>
#include <vtr/color/gamut.hpp>
#include <vtr/color/gamut_edge.hpp>

namespace vtr::theme::detail {

// A tone as a screen with the colors of `Gamut` shows it: each channel ends at what it has.
template <class Gamut>
struct shown_tone {
  using linear = color::rgb_linear<typename Gamut::definition>;
  color::color<linear, double> light;

  constexpr explicit shown_tone(const color::color<color::oklch, double>& wanted) noexcept
      : light(color::convert<linear>(wanted)) {}

  // Whether the gamut has the tone, but for this much light under 0 or over 1.
  constexpr bool is_in(double slack) const noexcept {
    for (const double v : light.c)
      if (!(v >= -slack && v <= 1 + slack))
        return false;
    return true;
  }
  constexpr color::color<color::oklch, double> clipped() const noexcept {
    return color::convert<color::oklch>(color::clip(light));
  }
  // How far what is shown is from the tone, in Oklab.
  constexpr double miss(const color::color<color::oklch, double>& wanted) const noexcept {
    return color::delta_e_ok(color::convert<color::oklab>(color::clip(light)),
                             color::convert<color::oklab>(wanted));
  }
};

// Whether no gap begins at this hue: they are found from 261.2 to 264.2 degrees in sRGB and from
// 241.8 to 245.2 in Rec. 2020, and P3 has none. Without this question every cut color of a theme
// would be tried. Of a hue beyond one turn it says no, and then the way is tried.
constexpr bool has_no_gap(double hue) noexcept {
  return (hue >= 0 && hue < 236) || (hue > 270 && hue < 360 + 236);
}

// `cut` is `wanted` with the chroma of the first exit. When a gap begins there, this is the tone
// in the gap or behind it with the most chroma that a screen shows without a difference to the
// eye, up to what is wanted, and as the screen shows it; else `cut`. The studio's color field
// has the same limit `unseen` (examples/theme-studio/studio/field.cpp): change both.
template <class Gamut>
constexpr color::color<color::oklch, double>
over_the_gap(const color::color<color::oklch, double>& wanted,
             const color::color<color::oklch, double>& cut) noexcept {
  constexpr double unseen = 0.0025; // of the 0.02 in Oklab that is just noticeable
  constexpr double step = 0.002;
  auto at = cut, best = cut;
  bool is_gap = false;
  double last = 0;
  // On the way out the miss only grows, but over a gap, where it falls again.
  for (int i = 1;; ++i) {
    at[1] = cut[1] + i * step;
    const double miss = shown_tone<Gamut>(at).miss(at);
    if (!(miss < unseen))
      break;
    is_gap = is_gap || miss < last;
    last = miss;
    best[1] = at[1] < wanted[1] ? at[1] : wanted[1];
  }
  return is_gap ? shown_tone<Gamut>(best).clipped() : cut;
}

// See the top of this file. The lightness ends at 0 and at 1.
template <class Gamut>
constexpr color::color<color::oklch, double>
cut_to(color::color<color::oklch, double> wanted) noexcept {
  wanted[0] = wanted[0] < 0 ? 0 : (wanted[0] > 1 ? 1 : wanted[0]);
  if (!(wanted[1] > 0))
    return wanted;
  auto cut = wanted;
  cut[1] = color::max_chroma<Gamut>(wanted[0], wanted[2], wanted[1]);
  // The decimals of a basic_shade move a color of the gamut out by less than this, in linear
  // light: measured for each color of 3 times 8 bits, in sRGB, P3 and Rec. 2020.
  constexpr double rounding = 3e-5;
  if (cut[1] == wanted[1] || shown_tone<Gamut>(wanted).is_in(rounding))
    return wanted;
  return has_no_gap(wanted[2]) ? cut : over_the_gap<Gamut>(wanted, cut);
}

} // namespace vtr::theme::detail
