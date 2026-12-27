// Where the partners of a brand color lie on the wheel: what derivation.hpp starts the second
// and the third color from.
#pragma once

#include <vtr/color/gamut.hpp>
#include <vtr/theme/core_rules.hpp>
#include <vtr/theme/detail/category_search.hpp>
#include <vtr/theme/hex.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme::detail {

// A color with less chroma than this is nearly grey, and has nothing across the wheel; with
// less than `no_hue` it does not even lean to a hue.
inline constexpr double nearly_grey = 0.03, no_hue = 0.003;
// What the partner of such a brand has in the place of the brand's own: its chroma, and the hue
// when the brand leans nowhere, a blue.
inline constexpr double lent_chroma = 0.12, lent_hue = 250;
// The chroma of the third color of such a brand: less, so that one color of the theme leads.
inline constexpr double lent_quietly = 0.08;
// How far a partner's hue is from the red of `danger`.
inline constexpr double kept_from_danger = 32;

// The lightness of a partner: near to where its hue is strongest, since the partner of a yellow
// is a blue, not a pale one, with some of the brand's own.
constexpr double lightness_of_partner(double brand, double hue) noexcept {
  double strongest = 0.5, chroma = 0;
  for (double lightness = 0.5; lightness < 0.86; lightness += 0.05)
    if (const double now = color::max_chroma<color::srgb>(lightness, hue); now > chroma)
      chroma = now, strongest = lightness;
  constexpr double kept = 0.35; // of the brand's own lightness
  return strongest + (brand - strongest) * kept;
}

// Whether two fills would be taken for one another: Oklab with half the lightness, which a
// shadow or a pressed button changes too.
template <class Color>
constexpr bool close(const Color& first, const Color& second) noexcept {
  constexpr double near = 0.1;
  auto here = first.template as<color::oklab>(), there = second.template as<color::oklab>();
  here.c[0] /= 2;
  there.c[0] /= 2;
  return color::delta_e_ok(here, there) < near;
}
// How far the third color goes from the others for every vision: a little more than the 0.05
// that a remark wants, for the rounding to bytes.
inline constexpr double third_apart = 0.052;

// The hue that is asked of the third color. A harmony has two partners, and it is that of the
// other one; beside a second color that was given, it is the middle of the wider arc between
// that and the brand, the hue farthest from both. A grey brand has the harmony's angle between
// the two partners, from the second color on.
constexpr double wanted_other_hue(const recipe& from, const tone& brand,
                                  const tone& second) noexcept {
  const bool grey = brand[1] < nearly_grey;
  if (!from.has_second) {
    const double other = degrees_of_other(from.turn);
    if (!grey)
      return brand[2] + other;
    return (brand[1] < no_hue ? lent_hue : brand[2]) + other - degrees_of(from.turn);
  }
  const bool second_grey = second[1] < nearly_grey;
  if (grey || second_grey)
    return grey && second_grey ? lent_hue : (grey ? second[2] : brand[2]) + 180;
  const double between = second[2] - brand[2], half = brand[2] + between / 2;
  return fmath::fabs(between) < 180 ? half + 180 : half;
}

// The nearest hue to that one which is not the red of `danger`, nor that of the second color or
// of the brand: the second color may have moved away from the red to where this one was.
constexpr double other_hue(const recipe& from, const tone& brand, const tone& second) noexcept {
  constexpr double kept_from_second = 32, kept_from_brand = neighbour_degrees - 2;
  const double wanted = wanted_other_hue(from, brand, second);
  const auto clear = [&](double hue) {
    return hue_distance(hue, danger_hue) >= kept_from_danger &&
           (second[1] < nearly_grey || hue_distance(hue, second[2]) >= kept_from_second) &&
           (brand[1] < nearly_grey || hue_distance(hue, brand[2]) >= kept_from_brand);
  };
  for (int off = 0; off < 180; ++off)
    for (const double way : {1.0, -1.0})
      if (clear(wanted + way * off))
        return wanted + way * off;
  return wanted; // not reached: the three take little more than half of the wheel
}

} // namespace vtr::theme::detail
