// Colors for things of equal rank: the lanes of a display, the series of a chart.
//
//   constexpr auto lanes = categories<6>();          // one lightness: none looks more important
//   constexpr auto series = distinct<6>();           // some a little lighter: easier to tell apart
//   constexpr auto calm = categories<6>({.chroma = 0.08});
//
// The hues are placed to make the two most alike as different as possible, to normal vision
// and to protan, deutan and tritan vision together, and never two of them side by side on the
// wheel.
//
// Hue alone cannot do that for many colors: someone without red or green cones sees little
// more than blue against yellow. So `categories` suits up to four without another cue; give
// each of a larger set a label, a place or a shape as well. `distinct` does better where color
// is the only cue, and also wants another one beyond four.
#pragma once

#include <array>
#include <cstddef>
#include <span>

#include <vtr/theme/category_options.hpp>
#include <vtr/theme/detail/category_search.hpp>
#include <vtr/theme/hex.hpp>

namespace vtr::theme {

// N colors of equal rank and one lightness, none that could be taken for a color to avoid (the
// "failed" red, say): by `clear_of` degrees of hue and by 0.05 in Oklab, to color-blind vision
// too where the set itself is meant for it, as long as enough hues are left. The first has the
// hue asked for, or one near it that leaves room for the others. The first N - 1 are not the
// answer for N - 1: ask for as many as you have. More than 72 repeat.
template <std::size_t N>
  requires(N >= 1)
[[nodiscard]] constexpr std::array<hex, N> categories(const category_options& options = {},
                                                      std::span<const hex> avoid = {}) noexcept {
  constexpr double lightness = 0.7, blue = 250;
  constexpr std::size_t most = detail::category_wheel::candidates;
  const auto colors_of = [](const detail::category_wheel& wheel,
                            const detail::category_choice& chosen) {
    std::array<hex, N> out{};
    for (std::size_t i = 0; i < N; ++i)
      out[i] = wheel.color_of(0, chosen.member[i % most]);
    return out;
  };
  constexpr int count = static_cast<int>(N < most ? N : most);
  if (detail::spreads(options, avoid.size())) {
    const detail::category_wheel wide(count, {options.settled(lightness, blue, true), avoid, true});
    if (const detail::category_choice best = wide.best_of_all(); best.good)
      return colors_of(wide, best);
  }
  const detail::category_wheel wheel(count, {options.settled(lightness, blue), avoid});
  return colors_of(wheel, wheel.choose());
}

// The same with up to three lightnesses, a little apart, for a reader who has only the color
// to go by: one and a half to two times as far apart for the color blind, and no longer quite
// of one weight. With several colors to avoid the lightnesses are farther apart, so that up to
// six have room beside four statuses for the color blind, too.
template <std::size_t N>
  requires(N >= 1)
[[nodiscard]] constexpr std::array<hex, N> distinct(category_options options = {},
                                                    std::span<const hex> avoid = {}) noexcept {
  if (options.stagger == 0)
    options.stagger = -1;
  return categories<N>(options, avoid);
}

} // namespace vtr::theme
