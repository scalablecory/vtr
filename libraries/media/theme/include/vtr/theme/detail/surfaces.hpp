// How a theme places `ground`, `surface` and `raised` when the program gives one or two of them:
// the others follow, so that a person says "my page is white" and no more.
#pragma once

#include <span>

#include <vtr/theme/harmony.hpp>
#include <vtr/theme/hex.hpp>
#include <vtr/theme/recipe.hpp>
#include <vtr/theme/role.hpp>
#include <vtr/theme/rule.hpp>

namespace vtr::theme::detail {

inline constexpr int surface_count = 3;
inline constexpr role surface_roles[surface_count] = {roles::ground, roles::surface, roles::raised};

// The three as the rules give them, and which of them the program gave.
template <class Color>
struct surface_colors {
  Color value[surface_count]{};
  bool given[surface_count]{};

  [[nodiscard]] constexpr int count_given() const noexcept {
    return given[0] + given[1] + given[2];
  }
};

// Lightness for one of the three, `which`, given that `from` has the lightness `at`. `usual` is
// what they have when nothing is given. Two rules: each stays where it usually is while that is
// on its side of the given one, and else is one usual step away. In a light theme the step up
// ends at white, where a page, a card and a menu are one color and a border tells them apart.
constexpr double following(const double (&usual)[surface_count], int from, double at, int which,
                           mode shown) noexcept {
  const double step = usual[which] - usual[from];
  if (step < 0) {
    const double next = at + step > 0 ? at + step : 0;
    return usual[which] < next ? usual[which] : next;
  }
  if (shown == mode::dark) {
    const double next = at + step < 1 ? at + step : 1;
    return usual[which] > next ? usual[which] : next;
  }
  // The room to white is shared as it usually is, but for a page far from white.
  constexpr double most_rise = 0.06;
  const double room = 1 - at < most_rise ? 1 - at : most_rise;
  return usual[from] < 1 ? at + room * step / (1 - usual[from]) : 1;
}

// Whether white or black has a contrast of `ratio` on all three.
template <class Color>
constexpr bool some_text_on(const surface_colors<Color>& all, double ratio) noexcept {
  needed_contrasts<Color> needed;
  needed.add(all.value, ratio);
  double margin = 1;
  if constexpr (rounded_by_screens<Color>)
    margin = screens_of<Color>::room; // the bytes of a surface have it too
  return needed.met_by(0, margin) || needed.met_by(1, margin);
}

// The three, where `usual` has their usual colors but for those given. A surface that follows
// takes the hue of the one it follows too: beside a cream page a card is not violet. Black and
// white have none to take, and leave it the brand's.
template <class Color>
constexpr surface_colors<Color> placed(const surface_colors<Color>& usual,
                                       const double (&lightness)[surface_count], mode shown,
                                       level wanted) noexcept {
  if (usual.count_given() == 0 || usual.count_given() == surface_count)
    return usual;
  surface_colors<Color> out = usual;
  int leader = 0; // of all that follow, or the lower of two
  while (!usual.given[leader])
    ++leader;
  for (int i = 0; i < surface_count; ++i) {
    if (usual.given[i])
      continue;
    // The given one below it, or else above.
    int from = leader;
    for (int k = 0; k < i; ++k)
      if (usual.given[k])
        from = k;
    const tone there = tone_of(usual.value[from]);
    double at = following(lightness, from, there[0], i, shown);
    // Between two, it stays between them.
    if (i == 1 && usual.given[0] && usual.given[2]) {
      const double low = there[0], high = tone_of(usual.value[2])[0];
      const double part = (lightness[1] - lightness[0]) / (lightness[2] - lightness[0]);
      at = (at - low) * (at - high) <= 0 ? at : low + (high - low) * part;
    }
    constexpr double nearly_black = 0.06, nearly_white = 0.995;
    tone next =
        there[0] < nearly_black || there[0] > nearly_white ? tone_of(usual.value[i]) : there;
    next[0] = at;
    out.value[i] = Color::fitted(next);
  }
  // A page that is neither light nor dark has room for text of one kind and little more: what
  // follows it then has its color.
  if (!some_text_on(out, for_text.at(wanted)))
    for (int i = 0; i < surface_count; ++i)
      if (!usual.given[i])
        out.value[i] = usual.value[leader];
  return out;
}

} // namespace vtr::theme::detail
