// From a recipe to colors:
//
//   const theme::by_mode<theme::palette> colors = theme::derive(look);   // colors[dark]
//   const theme::palette night = theme::derive(look, theme::dark);       // one of them
//
// derive goes through the rules in order: the library's, listed in core_rules.hpp, then the
// recipe's additions. Each color is rounded to 8 bits before the next rule reads it, so a
// theme is the same whether a color was derived or given, on every compiler and processor.
//
// Same recipe, same version of the library, same colors. A new version may derive better
// ones, and the CHANGELOG says so. A program or a link that wants to notice keeps the
// fingerprint of its seeds and gives it to recipe::expect.
#pragma once

#include <cstdint>

#include <vtr/theme/detail/derivation.hpp>
#include <vtr/theme/palette.hpp>
#include <vtr/theme/recipe.hpp>

namespace vtr::theme {

// The colors of a recipe in both modes, [light] and [dark]. It always gives a theme; whether
// that theme is any good is what check (check.hpp) says.
[[nodiscard]] constexpr by_mode<palette> derive(const recipe& from) noexcept {
  using derivation = detail::derivation<hex>;
  by_mode<palette> out;
  out.in_light = detail::nothing_yet<hex>(from, mode::light);
  out.in_dark = detail::nothing_yet<hex>(from, mode::dark);
  derivation light(from, out.in_light), dark(from, out.in_dark);
  for (int part = 0; part < derivation::parts(from); ++part) {
    if (const addition* const set = derivation::set_of(from, part)) {
      const detail::both_sets placed = detail::place_sets(*set, out.in_light, out.in_dark);
      light.take(*set, placed);
      dark.take(*set, placed);
      continue;
    }
    light.run(part);
    dark.run(part);
  }
  return out;
}

// The same in one mode. It takes half the time, unless the recipe has a set of categories,
// whose hues suit both modes: then ask for both at once when you need both.
[[nodiscard]] constexpr palette derive(const recipe& from, mode which) noexcept {
  using derivation = detail::derivation<hex>;
  const int parts = derivation::parts(from);
  for (int part = 0; part < parts; ++part)
    if (derivation::set_of(from, part) != nullptr)
      return derive(from)[which];
  palette out = detail::nothing_yet<hex>(from, which);
  derivation work(from, out);
  for (int part = 0; part < parts; ++part)
    work.run(part);
  return out;
}

// The partner of the brand color, given or found, as the theme has it in both modes. It takes a
// fraction of the work of a theme: for a picker that shows what each harmony would give.
[[nodiscard]] constexpr hex partner_of(const recipe& from) noexcept {
  palette out = detail::nothing_yet<hex>(from, mode::light);
  detail::derivation<hex>(from, out).run(0);
  return out.find(roles::partner).value_or(from.seed.value);
}

namespace detail {
// The sets that a fingerprint covers beside the library's roles, always these two, since a new
// version may choose the colors of a set differently too.
inline constexpr addition probes[] = {
    {role_set{"level", 4}, true,
     categories().clear_of(roles::danger).readable_on(roles::surface, for_marks)},
    {role_set{"staggered", 6}, true, distinct().clear_of(roles::danger)}};

// FNV-1a over the colors of the library's own roles in both modes and of the two probes;
// never 0, which stands for "not given".
constexpr std::uint32_t fingerprint_of(const palette& light, const palette& dark,
                                       const both_sets& level,
                                       const both_sets& staggered) noexcept {
  std::uint32_t sum = 2166136261u;
  const auto add = [&](hex value) {
    for (int shift = 16; shift >= 0; shift -= 8)
      sum = (sum ^ (value.code >> shift & 0xff)) * 16777619u;
  };
  constexpr int given = 2, rules = static_cast<int>(sizeof core_rules / sizeof core_rules[0]);
  for (const palette* each : {&light, &dark})
    for (int i = 0; i < given + rules; ++i)
      if (i < given || core_rules[i - given].in_fingerprint)
        add(each->value[i]);
  for (int look = 0; look < 2; ++look) {
    for (int i = 0; i < probes[0].who.count; ++i)
      add(level.value[look][i]);
    for (int i = 0; i < probes[1].who.count; ++i)
      add(staggered.value[look][i]);
  }
  return sum == 0 ? 1 : sum;
}
} // namespace detail

// A number for what this version of the library derives from the seeds, the partner and the
// contrast level of a recipe, in both modes: its roles, and a set of categories of each kind.
// Overrides and additions do not change it, nor does a role that a later version adds: it
// differs only when the seeds do, or when the library has learnt to derive them differently.
[[nodiscard]] constexpr std::uint32_t fingerprint(const recipe& of) noexcept {
  const by_mode<palette> colors = derive(of.seeds_only());
  const palette &light = colors.in_light, &dark = colors.in_dark;
  return detail::fingerprint_of(light, dark, detail::place_sets(detail::probes[0], light, dark),
                                detail::place_sets(detail::probes[1], light, dark));
}

} // namespace vtr::theme
