// From a recipe to colors:
//
//   const theme::palette night = theme::derive(look, theme::dark);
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

// The colors of a recipe in one mode. It always gives a theme; whether that theme is any good
// is what check (check.hpp) says. About 11 KiB of stack.
[[nodiscard]] constexpr palette derive(const recipe& from, mode which) noexcept {
  detail::derivation work(from, which);
  for (int part = 0; part + 1 < detail::derivation::parts(from); ++part)
    (void)work.run(part);
  return work.run(detail::derivation::parts(from) - 1);
}

namespace detail {
// FNV-1a over the colors of the two themes; never 0, which stands for "not given".
constexpr std::uint32_t fingerprint_of(const palette& light, const palette& dark) noexcept {
  std::uint32_t sum = 2166136261u;
  for (const palette* each : {&light, &dark})
    for (int i = 0; i < each->count; ++i)
      for (int shift = 16; shift >= 0; shift -= 8)
        sum = (sum ^ (each->value[i].code >> shift & 0xff)) * 16777619u;
  return sum == 0 ? 1 : sum;
}
} // namespace detail

// A number for what this version of the library derives from the seeds, the partner and the
// contrast level of a recipe, in both modes. Overrides and additions do not change it: it
// differs only when the seeds do, or when the library has learnt to derive them differently.
[[nodiscard]] constexpr std::uint32_t fingerprint(const recipe& of) noexcept {
  const recipe seeds = of.seeds_only();
  return detail::fingerprint_of(derive(seeds, mode::light), derive(seeds, mode::dark));
}

} // namespace vtr::theme
