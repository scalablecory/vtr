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
#include <string_view>

#include <vtr/theme/check.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/detail/wide_checked.hpp>
#include <vtr/theme/finding.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme {

namespace detail {
// The theme after part `Part`, and the findings. Compilers limit the steps of one constant
// expression (clang to about a million), so each part is one. Whatever the type of color, the
// colors of a set are placed in the theme of hex.
template <const addition& Set, const palette& Light, const palette& Dark>
struct placement;
template <const recipe& Recipe, mode Mode, int Part = derivation<hex>::parts(Recipe) - 1,
          class Color = hex>
inline constexpr basic_palette<Color> derived = [] {
  using work = derivation<Color>;
  basic_palette<Color> out = derived<Recipe, Mode, Part - 1, Color>;
  if constexpr (constexpr const addition* set = work::set_of(Recipe, Part); set != nullptr)
    work(Recipe, out)
        .take(*set, placement<*set, derived<Recipe, mode::light, Part - 1>,
                              derived<Recipe, mode::dark, Part - 1>>::template both<Color>);
  else
    work(Recipe, out).run(Part);
  return out;
}();
template <const recipe& Recipe, mode Mode, class Color>
inline constexpr basic_palette<Color> derived<Recipe, Mode, 0, Color> = [] {
  basic_palette<Color> out = nothing_yet<Color>(Recipe, Mode);
  derivation<Color>(Recipe, out).run(0);
  return out;
}();
// What category_wheel::choose gives, each attempt an expression of its own.
template <const category_wheel& Wheel, int Which>
inline constexpr category_choice attempted =
    category_wheel::better(attempted<Wheel, Which - 1>, Wheel.attempt(Which));
template <const category_wheel& Wheel>
inline constexpr category_choice attempted<Wheel, 0> = Wheel.attempt(0);
template <const category_wheel& Wheel, int Which = 0>
consteval const category_choice& best_attempt() {
  if constexpr (attempted<Wheel, Which>.ends || Which + 1 == Wheel.attempts())
    return attempted<Wheel, Which>;
  else
    return best_attempt<Wheel, Which + 1>();
}
template <const category_wheel& Wheel>
inline constexpr category_wheel roomier_than = Wheel.roomier();
template <const category_wheel& Wheel>
consteval const category_choice& chosen() {
  constexpr const category_choice& best = best_attempt<Wheel>();
  if constexpr (Wheel.is_crowded(best))
    return category_wheel::better(best, best_attempt<roomier_than<Wheel>>());
  else
    return best;
}
// The colors of a set, chosen once for both modes, given the themes before it: what
// place_sets gives.
template <const addition& Set, const palette& Light, const palette& Dark, bool Wide>
struct wheel_for {
  static constexpr set_look in_light = look_of(Set, Light, Wide);
  static constexpr set_look in_dark = look_of(Set, Dark, Wide);
  static constexpr category_wheel half{Set.who.count, in_light.view()};
  static constexpr category_wheel wheel = half.with(in_dark.view());
};
template <const addition& Set, const palette& Light, const palette& Dark>
struct placement {
  using usual = wheel_for<Set, Light, Dark, false>;
  using wide = wheel_for<Set, Light, Dark, true>;
  static consteval bool is_wide() {
    if constexpr (!spreads(Set.how.options, usual::in_light.avoided))
      return false;
    else if constexpr (!wide::in_light.readable || !wide::in_dark.readable)
      return false;
    else
      return best_attempt<wide::wheel>().good;
  }
  template <class Color>
  static consteval basic_both_sets<Color> place() {
    if constexpr (is_wide())
      return sets_of<Color>(Set, wide::wheel, best_attempt<wide::wheel>());
    else
      return sets_of<Color>(Set, usual::wheel, chosen<usual::wheel>());
  }
  template <class Color>
  static constexpr basic_both_sets<Color> both = place<Color>();
};

template <const recipe& Recipe, const palette& Colors, int Part>
inline constexpr report examined =
    examination<hex>(Recipe, Colors, examined<Recipe, Colors, Part - 1>).run(Part);
template <const recipe& Recipe, const palette& Colors>
inline constexpr report examined<Recipe, Colors, 0> = examination<hex>(Recipe, Colors).run(0);

template <const recipe& Recipe>
inline constexpr recipe seeds_of = Recipe.seeds_only();

// The library's own colors from the seeds alone. Without overrides the theme has them.
template <const recipe& Recipe, mode Mode>
consteval const palette& from_seeds() {
  if constexpr (Recipe.replacements.count == 0)
    return derived<Recipe, Mode, derivation<hex>::library_parts(Recipe) - 1>;
  else
    return derived<seeds_of<Recipe>, Mode>;
}
template <const recipe& Recipe, int Which>
inline constexpr const both_sets& probed =
    placement<probes[Which], from_seeds<Recipe, mode::light>(),
              from_seeds<Recipe, mode::dark>()>::template both<hex>;

// The fingerprint, going on with the wider themes of the seeds.
template <const recipe& Recipe, mode Mode, std::uint32_t Sum>
consteval std::uint32_t with_wider_of() {
  std::uint32_t sum = Sum;
  if constexpr (seeds_of<Recipe>.widest() >= gamut::p3)
    sum = fingerprint_with(
        sum, themes_for<seeds_of<Recipe>, from_seeds<Recipe, Mode>(), color::display_p3>::colors);
  if constexpr (seeds_of<Recipe>.widest() >= gamut::rec2020)
    sum = fingerprint_with(
        sum, themes_for<seeds_of<Recipe>, from_seeds<Recipe, Mode>(), color::rec2020>::colors);
  return sum;
}

template <const recipe& Recipe, const palette& Colors>
consteval report whole_report() {
  report out = examined<Recipe, Colors, examination<hex>::parts(Recipe) - 1>;
  if constexpr (Recipe.expected != 0) {
    constexpr std::uint32_t plain =
        fingerprint_of(from_seeds<Recipe, mode::light>(), from_seeds<Recipe, mode::dark>(),
                       probed<Recipe, 0>, probed<Recipe, 1>);
    constexpr std::uint32_t light = with_wider_of<Recipe, mode::light, plain>();
    compare_fingerprint(out, Recipe, with_wider_of<Recipe, mode::dark, light>());
  }
  return out;
}

template <const recipe& Recipe, mode Mode>
inline constexpr report findings_of = whole_report<Recipe, derived<Recipe, Mode>>();
// Worked out only in a program that reads them, or whose recipe wants none.
template <const recipe& Recipe, mode Mode>
inline constexpr report remarks_of = remarks(Recipe, derived<Recipe, Mode>);

// The colors of a theme that passes; the only way to them, so that nothing reads others.
//
// The message is a C++26 feature that both compilers have in C++23 with a warning.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wc++26-extensions"
template <const recipe& Recipe, mode Mode>
consteval const palette& passed() {
  static_assert(findings_of<Recipe, Mode>.ok(), explain(findings_of<Recipe, Mode>, Mode));
  if constexpr (Recipe.without_remarks)
    static_assert(remarks_of<Recipe, Mode>.ok(),
                  explain(remarks_of<Recipe, Mode>, Mode, ", a remark"));
  return derived<Recipe, Mode>;
}
#pragma GCC diagnostic pop

template <const recipe& Recipe, mode Mode>
inline constexpr narrowed_palette narrowed{passed<Recipe, Mode>()};
// The hexes as a program reads them, of a type that says so when there is more.
template <const recipe& Recipe, mode Mode>
consteval const auto& hexes_of() {
  if constexpr (Recipe.widest() == gamut::srgb)
    return passed<Recipe, Mode>();
  else
    return narrowed<Recipe, Mode>;
}

// Not constexpr: calling it stops a constant expression, and its name is the message.
inline void the_theme_has_no_such_role_add_it_to_the_recipe() {}
} // namespace detail

// The theme of a recipe: checked<look> has both modes, checked<look, dark> the one. `Recipe`
// is a constexpr variable with static storage: at namespace scope, or `static constexpr` in a
// function.
template <const recipe& Recipe, mode... Only>
struct checked;

// One mode, and only that one is checked. A role gives a hex.
template <const recipe& Recipe, mode Mode>
struct checked<Recipe, Mode> {
  static constexpr const auto& colors = detail::hexes_of<Recipe, Mode>();
  // The screens it has colors for, and those of one kind: for css.hpp and `on` (wide.hpp).
  static constexpr gamut widest = Recipe.widest();
  template <class Gamut>
  using on = detail::themes_for<Recipe, detail::derived<Recipe, Mode>, Gamut>;
  // What is no fault but worth knowing (check.hpp). The compiler prints none of it by itself:
  // recipe::no_remarks makes it do so.
  static constexpr const report& remarks = detail::remarks_of<Recipe, Mode>;

  consteval checked() {
    (void)detail::passed<Recipe, Mode>();
    detail::pass_wider<Recipe, detail::derived<Recipe, Mode>>();
  }

  // The color of a role. A role the theme does not have does not compile.
  consteval hex operator[](const role& who) const {
    const int at = colors.index(who);
    if (at < 0)
      detail::the_theme_has_no_such_role_add_it_to_the_recipe();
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
    detail::pass_wider<Recipe, detail::derived<Recipe, mode::light>>();
    detail::pass_wider<Recipe, detail::derived<Recipe, mode::dark>>();
  }

  consteval by_mode<hex> operator[](const role& who) const { return {in_light[who], in_dark[who]}; }

  template <const role_set& Set>
  [[nodiscard]] static consteval auto all() {
    return by_mode{in_light.template all<Set>(), in_dark.template all<Set>()};
  }
};

} // namespace vtr::theme
