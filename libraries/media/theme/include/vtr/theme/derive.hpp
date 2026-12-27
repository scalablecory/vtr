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
#include <optional>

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

// One mode of a theme for every kind of screen: `srgb` is what derive gives (hexes, or the
// shades of derive_unrounded), and the wider ones are there up to `widest`, the first gamut that
// has every color given.
template <class Plain>
struct basic_wide_palette {
  basic_palette<Plain> srgb{};
  basic_palette<p3_shade> p3{};
  basic_palette<rec2020_shade> rec2020{};
  gamut widest = gamut::srgb;
};
using wide_palette = basic_wide_palette<hex>;

namespace detail {
// A theme in the type of a wider one: the same colors.
template <class Color, class Narrower>
constexpr basic_palette<Color> widened(const basic_palette<Narrower>& from) noexcept {
  basic_palette<Color> out;
  out.count = from.count;
  out.shown = from.shown;
  out.wanted = from.wanted;
  out.dropped = from.dropped;
  for (int i = 0; i < from.count; ++i) {
    out.who[i] = from.who[i];
    out.value[i] = Color(from.value[i]);
  }
  return out;
}
// The theme of a wider gamut, from that of the one before, out of line for the stack.
template <class Color, class Narrower>
[[gnu::noinline]] constexpr void widen(const recipe& from, const basic_palette<Narrower>& narrower,
                                       basic_palette<Color>& out) noexcept {
  const basic_palette<Color> before = widened<Color>(narrower);
  out = nothing_yet<Color>(from, narrower.shown);
  derivation<Color> work(from, out, before);
  for (int part = 0; part < work.parts(from); ++part)
    work.run(part);
}
template <class Plain>
constexpr void widen_all(const recipe& from, basic_wide_palette<Plain>& out) noexcept {
  out.widest = from.widest();
  if (out.widest >= gamut::p3)
    widen(from, out.srgb, out.p3);
  if (out.widest >= gamut::rec2020)
    widen(from, out.p3, out.rec2020);
}
} // namespace detail

// The colors of a recipe for every kind of screen, in both modes. For a recipe of sRGB colors
// it is derive's theme and no other.
[[nodiscard]] constexpr by_mode<wide_palette> derive_wide(const recipe& from) noexcept {
  by_mode<wide_palette> out;
  {
    const by_mode<palette> plain = derive(from);
    out.in_light.srgb = plain.in_light;
    out.in_dark.srgb = plain.in_dark;
  }
  detail::widen_all(from, out.in_light);
  detail::widen_all(from, out.in_dark);
  return out;
}
[[nodiscard]] constexpr wide_palette derive_wide(const recipe& from, mode which) noexcept {
  wide_palette out;
  out.srgb = derive(from, which);
  detail::widen_all(from, out);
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
template <class Color>
constexpr given_color wider_partner(const recipe& from, const palette& plain) noexcept {
  basic_palette<Color> out = nothing_yet<Color>(from, mode::light);
  const basic_palette<Color> before = widened<Color>(plain);
  derivation<Color>(from, out, before).run(0);
  return *out.find(roles::partner);
}
} // namespace detail
// The same as the theme for the widest gamut of the recipe has it: the color to give `partner`
// for a theme that keeps it.
[[nodiscard]] constexpr given_color widest_partner_of(const recipe& from) noexcept {
  if (from.has_second)
    return from.second_seed;
  palette out = detail::nothing_yet<hex>(from, mode::light);
  detail::derivation<hex>(from, out).run(0);
  switch (from.widest()) {
  case gamut::srgb:
    return *out.find(roles::partner);
  case gamut::p3:
    return detail::wider_partner<p3_shade>(from, out);
  default:
    return detail::wider_partner<rec2020_shade>(from, out);
  }
}

// The other partner, which a third color starts from, as the two functions above have the first;
// nothing of a harmony that has none. The recipe need not ask for a third color.
[[nodiscard]] constexpr std::optional<hex> other_partner_of(const recipe& from) noexcept {
  const recipe asked = from.third_from == third_color::given ? from : from.third();
  if (!asked.has_third())
    return std::nullopt;
  palette out = detail::nothing_yet<hex>(asked, mode::light);
  detail::derivation<hex> work(asked, out);
  work.run(0);
  work.put_other_partner();
  return *out.find(roles::other_partner);
}
namespace detail {
template <class Color, class Narrower>
constexpr Color wider_other_partner(const recipe& from, const Narrower& narrower) noexcept {
  basic_palette<Color> before, out = nothing_yet<Color>(from, mode::light);
  before.value[derivation<Color>::core_roles] = Color(narrower);
  derivation<Color>(from, out, before).put_other_partner();
  return *out.find(roles::other_partner);
}
} // namespace detail
[[nodiscard]] constexpr std::optional<given_color>
widest_other_partner_of(const recipe& from) noexcept {
  if (from.third_from == third_color::given)
    return from.third_seed;
  const auto plain = other_partner_of(from);
  if (!plain || from.widest() == gamut::srgb)
    return plain ? std::optional<given_color>(*plain) : std::nullopt;
  const recipe asked = from.third();
  const p3_shade wider = detail::wider_other_partner<p3_shade>(asked, *plain);
  if (from.widest() == gamut::p3)
    return wider;
  return detail::wider_other_partner<rec2020_shade>(asked, wider);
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
    for (int i = 0; i < each->count; ++i) // beyond the rules, those of a third color
      if (i < given || i >= given + rules || core_rules[i - given].in_fingerprint)
        add(each->value[i]);
  for (int look = 0; look < 2; ++look) {
    for (int i = 0; i < probes[0].who.count; ++i)
      add(level.value[look][i]);
    for (int i = 0; i < probes[1].who.count; ++i)
      add(staggered.value[look][i]);
  }
  return sum == 0 ? 1 : sum;
}
// The same, going on with a theme for a wider gamut.
template <class Color>
constexpr std::uint32_t fingerprint_with(std::uint32_t sum,
                                         const basic_palette<Color>& wide) noexcept {
  constexpr int given = 2, rules = static_cast<int>(sizeof core_rules / sizeof core_rules[0]);
  for (int i = 0; i < wide.count; ++i)
    if (i < given || i >= given + rules || core_rules[i - given].in_fingerprint)
      for (const std::int32_t each :
           {wide.value[i].lightness, wide.value[i].chroma, wide.value[i].hue})
        for (int shift = 16; shift >= 0; shift -= 8)
          sum = (sum ^ (static_cast<std::uint32_t>(each) >> shift & 0xff)) * 16777619u;
  return sum == 0 ? 1 : sum;
}
// Out of line, so that a recipe of sRGB colors does not reserve the stack for it.
[[gnu::noinline]] constexpr std::uint32_t with_wider(std::uint32_t sum, const recipe& seeds,
                                                     const palette& plain) noexcept {
  wide_palette all;
  all.srgb = plain;
  widen_all(seeds, all);
  sum = fingerprint_with(sum, all.p3);
  return all.widest >= gamut::rec2020 ? fingerprint_with(sum, all.rec2020) : sum;
}
} // namespace detail

// A number for what this version of the library derives from the seeds, the partners and the
// contrast level of a recipe, in both modes: its roles, and a set of categories of each kind.
// Overrides and additions do not change it, nor does a role that a later version adds: it
// differs only when the seeds do, or when the library has learnt to derive them differently.
[[nodiscard]] constexpr std::uint32_t fingerprint(const recipe& of) noexcept {
  const recipe seeds = of.seeds_only();
  const by_mode<palette> colors = derive(seeds);
  const palette &light = colors.in_light, &dark = colors.in_dark;
  const std::uint32_t sum =
      detail::fingerprint_of(light, dark, detail::place_sets(detail::probes[0], light, dark),
                             detail::place_sets(detail::probes[1], light, dark));
  if (seeds.widest() == gamut::srgb)
    return sum;
  return detail::with_wider(detail::with_wider(sum, seeds, light), seeds, dark);
}

} // namespace vtr::theme
