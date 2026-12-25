// The themes for screens with more colors than sRGB, as checked.hpp and unrounded.hpp need
// them: derived and checked by the compiler, each part an expression of its own. A recipe of
// sRGB colors instantiates nothing of this.
#pragma once

#include <string_view>

#include <vtr/theme/check.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/finding.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>
#include <vtr/theme/shade.hpp>

namespace vtr::theme::detail {

// Which theme it is, and every finding on a line of its own. `what` they are is "" or
// ", a remark".
template <class Color>
constexpr auto explain(const basic_report<Color>& found, mode shown,
                       std::string_view what = "") noexcept {
  bounded_text<4096> out;
  out.add(shown == mode::light ? "light theme" : "dark theme");
  if constexpr (is_wide_color<Color>)
    out.add(gamut_of<typename Color::space> == gamut::p3 ? " for P3 screens"
                                                         : " for Rec. 2020 screens");
  out.add(what).add(": ");
  for (const auto& each : found)
    out.add(&each == found.begin() ? "" : "\n  ").add(describe(each).view());
  if (found.more > 0)
    out.add("\n  and ").add_number(static_cast<std::uint64_t>(found.more)).add(" more");
  return out;
}

// The theme of one gamut after a part, given that of the narrower one before it.
template <const auto& Narrower, class Color>
inline constexpr basic_palette<Color> start_of = widened<Color>(Narrower);
template <const recipe& Recipe, const auto& Narrower, class Color, int Part>
inline constexpr basic_palette<Color> wide_derived = [] {
  basic_palette<Color> out = wide_derived<Recipe, Narrower, Color, Part - 1>;
  derivation<Color>(Recipe, out, start_of<Narrower, Color>).run(Part);
  return out;
}();
template <const recipe& Recipe, const auto& Narrower, class Color>
inline constexpr basic_palette<Color> wide_derived<Recipe, Narrower, Color, 0> = [] {
  basic_palette<Color> out = nothing_yet<Color>(Recipe, Narrower.shown);
  derivation<Color>(Recipe, out, start_of<Narrower, Color>).run(0);
  return out;
}();
template <const recipe& Recipe, class Color, const basic_palette<Color>& Colors, int Part>
inline constexpr basic_report<Color> wide_examined =
    examination<Color>(Recipe, Colors, wide_examined<Recipe, Color, Colors, Part - 1>).run(Part);
template <const recipe& Recipe, class Color, const basic_palette<Color>& Colors>
inline constexpr basic_report<Color> wide_examined<Recipe, Color, Colors, 0> =
    examination<Color>(Recipe, Colors).run(0);

template <const recipe& Recipe, const auto& Narrower, class Color>
struct wider {
  static constexpr const basic_palette<Color>& colors =
      wide_derived<Recipe, Narrower, Color, derivation<Color>::parts(Recipe) - 1>;
  static constexpr const basic_report<Color>& findings =
      wide_examined<Recipe, Color,
                    wide_derived<Recipe, Narrower, Color, derivation<Color>::parts(Recipe) - 1>,
                    examination<Color>::parts(Recipe) - 1>;
  static constexpr basic_report<Color> remarks = theme::remarks(Recipe, colors);

// The message is a C++26 feature that both compilers have in C++23 with a warning.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wc++26-extensions"
  // The only way to the colors, for all but the code here.
  static consteval const basic_palette<Color>& passed() {
    static_assert(findings.ok(), explain(findings, Narrower.shown));
    if constexpr (Recipe.without_remarks)
      static_assert(remarks.ok(), explain(remarks, Narrower.shown, ", a remark"));
    return colors;
  }
#pragma GCC diagnostic pop
};

// The theme for screens of `Gamut`, given the one for sRGB; a recipe that needs less has it
// from its widest.
template <const recipe& Recipe, const auto& Plain, class Gamut>
struct themes_for {
  using shown = basic_shade<Gamut>;
  static constexpr basic_palette<shown> colors = widened<shown>(Plain);
  static consteval const basic_palette<shown>& passed() { return colors; }
};
template <const recipe& Recipe, const auto& Plain>
  requires(Recipe.widest() >= gamut::p3)
struct themes_for<Recipe, Plain, color::display_p3> : wider<Recipe, Plain, p3_shade> {};
template <const recipe& Recipe, const auto& Plain>
  requires(Recipe.widest() >= gamut::rec2020)
struct themes_for<Recipe, Plain, color::rec2020>
    : wider<Recipe, themes_for<Recipe, Plain, color::display_p3>::colors, rec2020_shade> {};
template <const recipe& Recipe, const auto& Plain>
  requires(Recipe.widest() == gamut::p3)
struct themes_for<Recipe, Plain, color::rec2020> {
  static constexpr basic_palette<rec2020_shade> colors =
      widened<rec2020_shade>(themes_for<Recipe, Plain, color::display_p3>::colors);
  static consteval const basic_palette<rec2020_shade>& passed() { return colors; }
};

// Refuses a recipe of which a wider theme does not pass.
template <const recipe& Recipe, const auto& Plain>
consteval void pass_wider() {
  if constexpr (Recipe.widest() >= gamut::p3)
    (void)themes_for<Recipe, Plain, color::display_p3>::passed();
  if constexpr (Recipe.widest() >= gamut::rec2020)
    (void)themes_for<Recipe, Plain, color::rec2020>::passed();
}

// The hexes of a theme that has more for wider screens: to write them as a style sheet with
// write_css_properties, a program says that it knows (srgb_alone).
struct narrowed_palette : palette {
  constexpr explicit narrowed_palette(const palette& from) noexcept : palette(from) {}
};

} // namespace vtr::theme::detail
