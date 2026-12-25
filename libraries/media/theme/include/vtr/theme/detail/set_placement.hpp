// The colors of a set of categories in a theme. They are chosen once, for both modes and for
// every gamut: a room that is purple by day is purple at night, and on every screen. So this
// works on sRGB colors alone, whatever the theme's are.
#pragma once

#include <cstddef>

#include <vtr/theme/categories.hpp>
#include <vtr/theme/detail/category_search.hpp>
#include <vtr/theme/harmony.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme::detail {

// The colors of a set in both modes.
template <class Color>
struct basic_both_sets {
  Color value[2][palette::most]{}; // by mode, then by member
};
using both_sets = basic_both_sets<hex>;

// What the rule of a set asks in one theme.
struct set_look {
  category_options options{};
  hex avoid[palette::most]{};
  std::size_t avoided = 0;
  bool wide = false;
  bool readable = true; // some lightness has the contrasts for every member

  [[nodiscard]] constexpr category_look view() const noexcept {
    return {options, {avoid, avoided}, wide};
  }
};

// The same, given that theme as it is before the set.
constexpr set_look look_of(const addition& set, const palette& theme, bool wide = false) noexcept {
  constexpr by_mode<double> usual_lightness{0.62, 0.74};
  constexpr double blue = 250; // for a brand without a hue
  const tone brand = tone_of(theme.value[0]);
  set_look out;
  for (const role& each : set.how.avoid)
    for (const hex one : theme.of(theme.meant(each, role::single, 0)))
      if (out.avoided < palette::most)
        out.avoid[out.avoided++] = one;
  out.wide = wide;
  out.options =
      set.how.options.settled(usual_lightness[theme.shown], brand[1] == 0 ? blue : brand[2], wide);
  needed_contrasts<hex> needed;
  for (const need& each : set.how.needs)
    if (each.is_contrast())
      needed.add(theme.of(theme.meant(each.other, role::single, 0)),
                 each.contrast_at(theme.wanted));
  if (!needed.empty())
    out.options = readable_on(out.options, needed);
  int first = 0;
  out.readable = !wide || needed.empty() || is_readable_on(out.options, needed, first);
  return out;
}

// The colors of a choice from the wheel.
template <class Color = hex>
constexpr basic_both_sets<Color> sets_of(const addition& set, const category_wheel& wheel,
                                         const category_choice& chosen) noexcept {
  constexpr int most = category_wheel::candidates;
  basic_both_sets<Color> out;
  for (int look = 0; look < 2; ++look)
    for (int i = 0; i < set.who.count && i < palette::most; ++i)
      out.value[look][i] =
          i < most ? wheel.color_of<Color>(look, chosen.member[i]) : out.value[look][i % most];
  return out;
}

template <class Color = hex>
constexpr basic_both_sets<Color> place_sets(const addition& set, const palette& light,
                                            const palette& dark) noexcept {
  const set_look in_light = look_of(set, light), in_dark = look_of(set, dark);
  if (spreads(set.how.options, in_light.avoided)) {
    const set_look wide_light = look_of(set, light, true), wide_dark = look_of(set, dark, true);
    const category_wheel wide =
        category_wheel(set.who.count, wide_light.view()).with(wide_dark.view());
    if (const category_choice best = wide.best_of_all();
        best.good && wide_light.readable && wide_dark.readable)
      return sets_of<Color>(set, wide, best);
  }
  const category_wheel wheel = category_wheel(set.who.count, in_light.view()).with(in_dark.view());
  return sets_of<Color>(set, wheel, wheel.choose());
}

} // namespace vtr::theme::detail
