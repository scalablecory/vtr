// The colors of a theme before they were rounded to 24 bits, for a style sheet in `oklch()`:
//
//   constexpr theme::unrounded<look> exact;
//   constexpr std::string_view sheet = theme::css_sheet<exact>;
//
//   :root{color-scheme:light dark;--ground:oklch(0.97324 0.00628 292.581);...}
//
// Each is the color of the same theme, `checked<look>`: rounded to 24 bits, it is that one to
// the bit. A screen of 10 bits, or a browser that mixes or fades the color, has the rest of
// it. A color that the program gave is the one it gave, `#6d28d9` as
// oklch(0.49067 0.24123 292.581).
//
// All that the theme must hold holds for these decimals too: they are checked as they are
// written, and where a contrast that the rounded colors have would be missed, one of the two
// is the decimals of its rounded color. Of 42 roles these are three or four.
//
// The compiler derives and checks such a theme once more. A program that does not name it
// pays nothing.
#pragma once

#include <vtr/theme/checked.hpp>
#include <vtr/theme/css.hpp>
#include <vtr/theme/detail/settling.hpp>
#include <vtr/theme/shade.hpp>

namespace vtr::theme {

namespace detail {
template <const recipe& Recipe, const basic_palette<shade>& Colors, int Part>
inline constexpr settling::examination::report shades_examined =
    settling::examination(Recipe, Colors, shades_examined<Recipe, Colors, Part - 1>).run(Part);
template <const recipe& Recipe, const basic_palette<shade>& Colors>
inline constexpr settling::examination::report shades_examined<Recipe, Colors, 0> =
    settling::examination(Recipe, Colors).run(0);

// The theme after so many rounds, each part of each an expression of its own.
template <const recipe& Recipe, mode Mode, int Round>
inline constexpr settling settled_after = [] {
  constexpr const settling& before = settled_after<Recipe, Mode, Round - 1>;
  settling out = before;
  out.take(Recipe,
           shades_examined<Recipe, before.colors, settling::examination::parts(Recipe) - 1>);
  return out;
}();
template <const recipe& Recipe, mode Mode>
inline constexpr settling settled_after<Recipe, Mode, 0>{
    derived<Recipe, Mode, derivation<traced_hex>::parts(Recipe) - 1, traced_hex>};

template <const recipe& Recipe, mode Mode>
inline constexpr settling given_up = [] {
  settling out = settled_after<Recipe, Mode, 0>;
  out.give_all_back();
  return out;
}();
template <const recipe& Recipe, mode Mode, int Round = 1>
consteval const basic_palette<shade>& settled() {
  if constexpr (settled_after<Recipe, Mode, Round>.done)
    return settled_after<Recipe, Mode, Round>.colors;
  else if constexpr (Round == settling::most_rounds)
    return given_up<Recipe, Mode>.colors;
  else
    return settled<Recipe, Mode, Round + 1>();
}

// A theme of these in one mode, from the plain themes in both, which place the sets.
constexpr basic_palette<shade> unrounded_of(const recipe& from, const by_mode<palette>& plain,
                                            mode shown) noexcept {
  using work = derivation<traced_hex>;
  auto traced = nothing_yet<traced_hex>(from, shown);
  work way(from, traced);
  for (int part = 0; part < work::parts(from); ++part) {
    const addition* const set = work::set_of(from, part);
    if (set == nullptr) {
      way.run(part);
      continue;
    }
    by_mode<palette> before = plain; // the themes up to the set
    before.in_light.count = before.in_dark.count = traced.count;
    way.take(*set, place_sets<traced_hex>(*set, before.in_light, before.in_dark));
  }
  settling out(traced);
  for (int round = 0; round < settling::most_rounds; ++round) {
    settling::examination look(from, out.colors);
    for (int part = 0; part + 1 < look.parts(from); ++part)
      (void)look.run(part);
    out.take(from, look.run(look.parts(from) - 1));
    if (out.done)
      return out.colors;
  }
  out.give_all_back();
  return out.colors;
}
} // namespace detail

// The same at run time, for write_css: what derive gives, unrounded. It takes several times as
// long as derive. A theme that check finds fault with has faults here too.
[[nodiscard]] constexpr by_mode<basic_palette<shade>>
derive_unrounded(const recipe& from) noexcept {
  const by_mode<palette> plain = derive(from);
  by_mode<basic_palette<shade>> out;
  out.in_light = detail::unrounded_of(from, plain, mode::light);
  out.in_dark = detail::unrounded_of(from, plain, mode::dark);
  return out;
}

// The same for every kind of screen, for write_wide_css: derive_wide, unrounded.
[[nodiscard]] constexpr by_mode<basic_wide_palette<shade>>
derive_wide_unrounded(const recipe& from) noexcept {
  by_mode<basic_wide_palette<shade>> out;
  {
    const by_mode<basic_palette<shade>> plain = derive_unrounded(from);
    out.in_light.srgb = plain.in_light;
    out.in_dark.srgb = plain.in_dark;
  }
  detail::widen_all(from, out.in_light);
  detail::widen_all(from, out.in_dark);
  return out;
}

// The theme of a recipe in both modes, or in the one that is named: css_sheet takes it, and a
// role gives a shade. A recipe whose theme does not pass its checks does not compile.
template <const recipe& Recipe, mode... Only>
struct unrounded;

// One mode, and only that one is checked.
template <const recipe& Recipe, mode Mode>
struct unrounded<Recipe, Mode> {
  static constexpr const basic_palette<shade>& colors = detail::settled<Recipe, Mode>();
  // As in checked: the wider themes start from the colors of this one.
  static constexpr gamut widest = Recipe.widest();
  template <class Gamut>
  using on = detail::themes_for<Recipe, detail::settled<Recipe, Mode>(), Gamut>;

  consteval unrounded() {
    (void)detail::passed<Recipe, Mode>();
    detail::pass_wider<Recipe, detail::settled<Recipe, Mode>()>();
  }

  // The color of a role. A role the theme does not have does not compile.
  consteval shade operator[](const role& who) const {
    const int at = colors.index(who);
    if (at < 0)
      detail::the_theme_has_no_such_role_add_it_to_the_recipe();
    return colors.value[at];
  }
};

// Both modes, as css_sheet wants them.
template <const recipe& Recipe>
struct unrounded<Recipe> {
  static constexpr unrounded<Recipe, mode::light> in_light{};
  static constexpr unrounded<Recipe, mode::dark> in_dark{};

  consteval unrounded() {
    (void)unrounded<Recipe, mode::light>();
    (void)unrounded<Recipe, mode::dark>();
  }

  consteval by_mode<shade> operator[](const role& who) const {
    return {in_light[who], in_dark[who]};
  }
};

} // namespace vtr::theme
