// A theme the compiler has checked.
//
//   inline constexpr auto look = theme::from(0x6d28d9);
//   inline constexpr theme::checked<look, theme::dark> night;   // compiles, or says why not
//
//   draw_text(night[text].pixel<b8g8r8x8>());                   // a constant
//   constexpr auto lanes = night.all<lane>();                   // std::array<hex, 8>
//
// A theme that breaks a requirement does not compile, and the error names both roles, their
// colors and the numbers. The whole work is done by the compiler: a color read with [] is an
// immediate value in the program, and nothing else of the theme is in it.
#pragma once

#include <array>
#include <cstddef>

#include <vtr/theme/check.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme {

namespace detail {
// Every finding on a line of its own.
constexpr auto explain(const report& found) noexcept {
  bounded_text<4096> out;
  for (const finding& each : found)
    out.add(&each == found.begin() ? "" : "\n  ").add(describe(each).view());
  if (found.more > 0)
    out.add("\n  and ").add_number(static_cast<std::uint64_t>(found.more)).add(" more");
  return out;
}

// The theme after part `Part`, and the findings. Compilers limit the steps of one constant
// expression (clang to about a million), so each part is one.
template <const recipe& Recipe, mode Mode, int Part>
inline constexpr palette derived = derivation(Recipe, derived<Recipe, Mode, Part - 1>).run(Part);
template <const recipe& Recipe, mode Mode>
inline constexpr palette derived<Recipe, Mode, 0> = derivation(Recipe, Mode).run(0);

template <const recipe& Recipe, const palette& Colors, int Part>
inline constexpr report examined =
    examination(Recipe, Colors, examined<Recipe, Colors, Part - 1>).run(Part);
template <const recipe& Recipe, const palette& Colors>
inline constexpr report examined<Recipe, Colors, 0> = examination(Recipe, Colors).run(0);
} // namespace detail

// The theme of a recipe in one mode. `Recipe` is a constexpr variable with static storage: at
// namespace scope, or `static constexpr` in a function.
template <const recipe& Recipe, mode Mode = mode::light>
struct checked {
  static constexpr const palette& colors =
      detail::derived<Recipe, Mode, detail::derivation::parts(Recipe) - 1>;
  static constexpr const report& findings =
      detail::examined<Recipe, detail::derived<Recipe, Mode, detail::derivation::parts(Recipe) - 1>,
                       detail::examination::parts(Recipe) - 1>;

  // The message is a C++26 feature that both compilers have in C++23 with a warning.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wc++26-extensions"
  consteval checked() {
    static_assert(findings.ok(), detail::explain(findings));
  }
#pragma GCC diagnostic pop

  // The color of a role. A role the theme does not have does not compile.
  consteval hex operator[](const role& who) const {
    const int at = colors.index(who);
    if (at < 0)
      throw "the theme has no such role";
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

} // namespace vtr::theme
