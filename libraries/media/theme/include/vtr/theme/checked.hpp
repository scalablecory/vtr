// A theme the compiler has checked, light and dark in one.
//
//   inline constexpr auto look = theme::from(0x6d28d9);
//   inline constexpr theme::checked<look> colors;         // compiles, or says why not
//
//   draw_text(colors[text][now].pixel<b8g8r8x8>());       // `now` is light or dark
//   for (const theme::hex each : colors.all<lane>()[now]) // std::array<hex, 8>
//     ...
//
// A theme that breaks a requirement does not compile, and the error names both roles, their
// colors and the numbers. The whole work is done by the compiler: a role read with [] is its
// two colors as constants (one, when the mode is a constant too), and nothing else of the
// theme is in the program.
//
// A program with one mode says which, and its colors are plain:
//
//   inline constexpr theme::checked<look, theme::dark> night;
//   draw_text(night[text].pixel<b8g8r8x8>());
//
// The compiler's work takes seconds, so a program of many files does it in one of them:
// declare the colors that the others need in a header, and define them where the theme is.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/theme/check.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/finding.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme {

namespace detail {
// Which theme it is, and every finding on a line of its own.
constexpr auto explain(const report& found, mode shown) noexcept {
  bounded_text<4096> out;
  out.add(shown == mode::light ? "light theme: " : "dark theme: ");
  for (const finding& each : found)
    out.add(&each == found.begin() ? "" : "\n  ").add(describe(each).view());
  if (found.more > 0)
    out.add("\n  and ").add_number(static_cast<std::uint64_t>(found.more)).add(" more");
  return out;
}

// The theme after part `Part`, and the findings. Compilers limit the steps of one constant
// expression (clang to about a million), so each part is one.
template <const recipe& Recipe, int Part>
struct placement; // of the set that a part derives
template <const recipe& Recipe, mode Mode, int Part = derivation::parts(Recipe) - 1>
inline constexpr palette derived = [] {
  palette out = derived<Recipe, Mode, Part - 1>;
  if constexpr (constexpr const addition* set = derivation::set_of(Recipe, Part); set != nullptr)
    derivation(Recipe, out).take(*set, placement<Recipe, Part>::both);
  else
    derivation(Recipe, out).run(Part);
  return out;
}();
template <const recipe& Recipe, mode Mode>
inline constexpr palette derived<Recipe, Mode, 0> = [] {
  palette out = nothing_yet(Recipe, Mode);
  derivation(Recipe, out).run(0);
  return out;
}();
// Chosen once, for both modes.
template <const recipe& Recipe, int Part>
struct placement {
  static constexpr both_sets both = derivation::place_sets(*derivation::set_of(Recipe, Part),
                                                           derived<Recipe, mode::light, Part - 1>,
                                                           derived<Recipe, mode::dark, Part - 1>);
};

template <const recipe& Recipe, const palette& Colors, int Part>
inline constexpr report examined =
    examination(Recipe, Colors, examined<Recipe, Colors, Part - 1>).run(Part);
template <const recipe& Recipe, const palette& Colors>
inline constexpr report examined<Recipe, Colors, 0> = examination(Recipe, Colors).run(0);

template <const recipe& Recipe>
inline constexpr recipe seeds_of = Recipe.seeds_only();

// The library's own colors from the seeds alone. Without overrides the theme has them.
template <const recipe& Recipe, mode Mode>
consteval const palette& from_seeds() {
  if constexpr (Recipe.replacements.count == 0)
    return derived<Recipe, Mode, derivation::core_parts - 1>;
  else
    return derived<seeds_of<Recipe>, Mode>;
}
template <const recipe& Recipe, int Which>
inline constexpr both_sets probed = derivation::place_sets(
    probes[Which], from_seeds<Recipe, mode::light>(), from_seeds<Recipe, mode::dark>());

template <const recipe& Recipe, const palette& Colors>
consteval report whole_report() {
  report out = examined<Recipe, Colors, examination::parts(Recipe) - 1>;
  if constexpr (Recipe.expected != 0)
    compare_fingerprint(out, Recipe,
                        fingerprint_of(from_seeds<Recipe, mode::light>(),
                                       from_seeds<Recipe, mode::dark>(), probed<Recipe, 0>,
                                       probed<Recipe, 1>));
  return out;
}

template <const recipe& Recipe, mode Mode>
inline constexpr report findings_of = whole_report<Recipe, derived<Recipe, Mode>>();

// The colors of a theme that passes; the only way to them, so that nothing reads others.
//
// The message is a C++26 feature that both compilers have in C++23 with a warning.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wc++26-extensions"
template <const recipe& Recipe, mode Mode>
consteval const palette& passed() {
  static_assert(findings_of<Recipe, Mode>.ok(), explain(findings_of<Recipe, Mode>, Mode));
  return derived<Recipe, Mode>;
}
#pragma GCC diagnostic pop

// Not constexpr: calling it stops a constant expression, and its name is the message.
inline void the_theme_has_no_such_role() {}
} // namespace detail

// The theme of a recipe: checked<look> has both modes, checked<look, dark> the one. `Recipe`
// is a constexpr variable with static storage: at namespace scope, or `static constexpr` in a
// function.
template <const recipe& Recipe, mode... Only>
struct checked;

// One mode, and only that one is checked. A role gives a hex.
template <const recipe& Recipe, mode Mode>
struct checked<Recipe, Mode> {
  static constexpr const palette& colors = detail::passed<Recipe, Mode>();
  // What is no fault but worth knowing (check.hpp). Worked out only in a program that reads it.
  static constexpr report remarks = theme::remarks(Recipe, colors);

  consteval checked() { (void)detail::passed<Recipe, Mode>(); }

  // The color of a role. A role the theme does not have does not compile.
  consteval hex operator[](const role& who) const {
    const int at = colors.index(who);
    if (at < 0)
      detail::the_theme_has_no_such_role();
    return colors.value[at];
  }

  // The colors of a set, for a loop at run time.
  template <const role_set& Set>
  [[nodiscard]] static consteval std::array<hex, static_cast<std::size_t>(Set.count)> all() {
    std::array<hex, static_cast<std::size_t>(Set.count)> out{};
    for (int i = 0; i < Set.count; ++i)
      out[static_cast<std::size_t>(i)] = checked{}[Set[i]];
    return out;
  }
};

// Both modes. A role gives a by_mode<hex>, to index with the mode that shows.
template <const recipe& Recipe>
struct checked<Recipe> {
  static constexpr checked<Recipe, mode::light> in_light{};
  static constexpr checked<Recipe, mode::dark> in_dark{};

  // Both are checked where the object is made, read or not.
  consteval checked() {
    (void)detail::passed<Recipe, mode::light>();
    (void)detail::passed<Recipe, mode::dark>();
  }

  consteval by_mode<hex> operator[](const role& who) const { return {in_light[who], in_dark[who]}; }

  template <const role_set& Set>
  [[nodiscard]] static consteval auto all() {
    return by_mode{in_light.template all<Set>(), in_dark.template all<Set>()};
  }
};

} // namespace vtr::theme
