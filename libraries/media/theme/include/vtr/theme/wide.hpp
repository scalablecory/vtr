// The colors of a checked theme for screens that have more than sRGB:
//
//   inline constexpr auto look = theme::from(theme::p3(0x00c26e));
//   inline constexpr theme::checked<look> colors;              // checked for both kinds
//
//   colors[accent][dark]                                       // for sRGB screens, a hex
//   theme::on<color::display_p3, colors>[accent][dark]         // for P3 ones, a p3_shade
//       .as<color::display_p3, float>()                        // in any space and precision
//
// Which themes there are follows from the colors that the recipe gives: always one for sRGB,
// then one for each gamut (P3, Rec. 2020) up to the first that has all of them. In a narrower
// one, a given color is the nearest that it has, and the theme is derived and checked for that.
// Asked for a wider screen than the recipe needs, `on` has the colors of the widest there is.
//
// Text is readable where a screen only claims its gamut: a contrast holds for the colors as
// they are and as they are when every channel ends at what a narrower screen has.
#pragma once

#include <vtr/theme/checked.hpp>
#include <vtr/theme/detail/wide_checked.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/shade.hpp>

namespace vtr::theme {

namespace detail {
// One mode of a theme for one gamut. `One` is a type that has `on`: checked<look, dark>.
template <class Gamut, class One>
struct on_screens {
  using shown = basic_shade<Gamut>;
  static constexpr const basic_palette<shown>& colors = One::template on<Gamut>::passed();

  // The color of a role. A role the theme does not have does not compile.
  consteval shown operator[](const role& who) const {
    const int at = colors.index(who);
    if (at < 0)
      the_theme_has_no_such_role_add_it_to_the_recipe();
    return colors.value[at];
  }
};
template <class Gamut, class Both>
  requires requires { Both::in_light; }
struct on_screens<Gamut, Both> {
  static constexpr on_screens<Gamut, std::remove_cvref_t<decltype(Both::in_light)>> in_light{};
  static constexpr on_screens<Gamut, std::remove_cvref_t<decltype(Both::in_dark)>> in_dark{};

  consteval by_mode<basic_shade<Gamut>> operator[](const role& who) const {
    return {in_light[who], in_dark[who]};
  }
};
} // namespace detail

// A theme for the screens of a gamut (color::display_p3 or color::rec2020), given the object of
// checked or unrounded: what that has for its own colors, with the shades of this gamut.
template <class Gamut, const auto& Theme>
inline constexpr detail::on_screens<Gamut, std::remove_cvref_t<decltype(Theme)>> on{};

} // namespace vtr::theme
