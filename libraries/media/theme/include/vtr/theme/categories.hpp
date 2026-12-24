// Colors for things of equal rank: the lanes of a display, the series of a chart.
//
//   constexpr auto lanes = categories<6>();          // one lightness: none looks more important
//   constexpr auto series = distinct<6>();           // three lightnesses: easier to tell apart
//   constexpr auto calm = categories<6>({.chroma = 0.08});
//
// The hues are placed to make the two most alike as different as possible, to normal vision
// and to protan, deutan and tritan vision together, and never two of them side by side on the
// wheel.
//
// Hue alone cannot do that for many colors: someone without red or green cones sees little
// more than blue against yellow. So `categories` suits up to four without another cue; give
// each of a larger set a label, a place or a shape as well. Where color is the only cue, use
// `distinct`, up to eight.
#pragma once

#include <array>
#include <cstddef>
#include <span>

#include <vtr/theme/harmony.hpp>
#include <vtr/theme/hex.hpp>

namespace vtr::theme {

// What the colors have in common.
struct category_options {
  double lightness = 0;  // 0 for the usual: 0.7, or what suits the mode of a theme
  double chroma = 0.13;  // the most; sRGB's weakest hue at this lightness may allow less
  double stagger = 0;    // of lightness, up and down; 0 for exactly one lightness
  double first_hue = -1; // below 0 for the usual: a blue, or the hue of a theme's brand
  double clear_of = 18;  // degrees kept from the hue of each color to avoid
  // The Oklab difference that the check of a theme asks between each two, to every vision;
  // below 0 for the usual (least_between, for_everyone).
  double least_apart = -1;

  // The options with nothing left open.
  [[nodiscard]] constexpr category_options settled(double usual_lightness,
                                                   double usual_hue) const noexcept {
    category_options out = *this;
    if (lightness <= 0)
      out.lightness = usual_lightness;
    if (first_hue < 0)
      out.first_hue = usual_hue;
    return out;
  }
  // Whether the check looks at `count` colors with every vision. Hue alone cannot give that
  // for more than four with one lightness: those are checked with normal vision, and a remark
  // says that each needs a label or a shape.
  [[nodiscard]] constexpr bool for_everyone(int count) const noexcept {
    constexpr int most_level = 4;
    return stagger != 0 || count <= most_level || least_apart >= 0;
  }
  [[nodiscard]] constexpr double least_between() const noexcept {
    constexpr double usual = 0.03;
    return least_apart >= 0 ? least_apart : usual;
  }
};

namespace detail {
inline constexpr double usual_stagger = 0.05;

constexpr double hue_distance(double a, double b) noexcept {
  const double off = fmath::fabs(a - b);
  constexpr double most_turned = 360e6; // beyond it, or not a number, there is no hue
  if (!(off < most_turned))
    return 0;
  const double d = off - 360.0 * static_cast<int>(off / 360);
  return d > 180 ? 360 - d : d;
}

// The search for a set: every color that could be chosen, and how far apart each two are to
// the vision that tells them apart worst. Exhaustive over single exchanges, not over sets.
struct category_search {
  static constexpr int candidates = 72;

  tone value[candidates]{};
  bool barred[candidates]{}; // too near a hue to avoid, or unclean
  // Squared distances in Oklab, 0 to a barred one; float, for the size of the object.
  float apart[candidates][candidates]{};
  int chosen[candidates]{};

  constexpr category_search(int count, const category_options& options,
                            std::span<const hex> avoid) noexcept {
    lay_out(options);
    for (const hex other : avoid)
      if (const tone t = tone_of(other); t[1] > 0)
        for (int i = 0; i < candidates; ++i)
          if (hue_distance(t[2], value[i][2]) < options.clear_of)
            barred[i] = true;
    measure(count);
  }

  // The best candidate for place `k`, given the other `among` places.
  constexpr void place(int k, int among) noexcept {
    float best = -1;
    for (int i = 0; i < candidates; ++i) {
      float least = barred[i] ? 0.0f : 4.0f;
      for (int other = 0; other < among && least > best; ++other)
        if (other != k && apart[i][chosen[other]] < least)
          least = apart[i][chosen[other]];
      if (least > best)
        best = least, chosen[k] = i;
    }
  }

private:
  // The wheel at one lightness, or at three.
  constexpr void lay_out(const category_options& options) noexcept {
    hues = options.stagger == 0 ? candidates : candidates / 3;
    const double step = 360.0 / hues;
    const double rise[3] = {0, -options.stagger, options.stagger};
    // One chroma for all, the most that the weakest hue has. But blue-green has so little when
    // it is dark that the others would turn dull for it: it may fall short by a quarter.
    double most[candidates]{}, chroma = options.chroma;
    for (int i = 0; i < candidates; ++i) {
      value[i] = {options.lightness + rise[i / hues], 0, options.first_hue + (i % hues) * step};
      most[i] = color::max_chroma<color::srgb>(value[i][0], value[i][2]);
      if (most[i] < chroma)
        chroma = most[i];
      // Yellow and orange turn to olive and brown when they are the darker ones of a set.
      constexpr double muddy = 85, reach = 45;
      if (rise[i / hues] < 0 && hue_distance(value[i][2], muddy) < reach)
        barred[i] = true;
    }
    if (constexpr double shortfall = 0.75; chroma < options.chroma)
      chroma = chroma / shortfall < options.chroma ? chroma / shortfall : options.chroma;
    for (int i = 0; i < candidates; ++i)
      value[i][1] = most[i] < chroma ? most[i] : chroma;
  }

  constexpr void measure(int count) noexcept {
    double seen[candidates][3 * sights::kinds]{}; // Oklab for each of the four visions
    for (int i = 0; i < candidates; ++i) {
      const sights each(color::convert<color::srgb_linear>(value[i]));
      for (int who = 0; who < sights::kinds; ++who)
        for (int k = 0; k < 3; ++k)
          seen[i][3 * who + k] = each.by[who].c[static_cast<std::size_t>(k)];
    }
    // Two hues nearer than this count as less apart than they are, so that a set does not
    // become three olives and a blue for the sake of the visions that see it best.
    constexpr double part_of_even = 0.65, most_kept = 45;
    const double even = part_of_even * 360 / count;
    const double kept = even < most_kept ? even : most_kept;
    double weight[candidates]{}; // by the places between two hues
    int hue_of[candidates]{};
    for (int i = 0; i < candidates; ++i) {
      const double turn = hue_distance(i * 360.0 / hues, 0);
      weight[i] = turn < kept ? turn * turn / (kept * kept) : 1.0;
      hue_of[i] = i % hues;
    }
    for (int i = 0; i < candidates; ++i) {
      if (barred[i])
        continue;
      const double* const here = seen[i];
      for (int j = 0; j < i; ++j) {
        if (barred[j])
          continue;
        const double* const there = seen[j];
        double least = 4;
        for (int at = 0; at < 3 * sights::kinds; at += 3) {
          const double x = here[at] - there[at], y = here[at + 1] - there[at + 1],
                       z = here[at + 2] - there[at + 2];
          if (const double sum = x * x + y * y + z * z; sum < least)
            least = sum;
        }
        const int between = hue_of[i] - hue_of[j];
        least *= weight[between < 0 ? -between : between];
        apart[i][j] = apart[j][i] = static_cast<float>(least);
      }
    }
  }

  int hues = candidates; // on the wheel of one lightness
};

// The options with their lightness moved, no further than it takes, to where the whole set has
// the contrast on the grounds. All move together: moved one by one, two could become one.
constexpr category_options readable_on(category_options options, const lit_grounds& grounds,
                                       double ratio) noexcept {
  const double end = grounds.roomier_end();
  const double edge = end == 0 ? options.stagger : -options.stagger; // towards the grounds
  const auto enough = [&](double lightness) {
    constexpr double margin = 1.015; // for the rounding to 8 bits
    constexpr int hues = 24;
    for (int i = 0; i < hues; ++i) {
      const tone value{lightness + edge, options.chroma, i * 360.0 / hues};
      const double most = color::max_chroma<color::srgb>(value[0], value[2]);
      const tone shown{value[0], most < options.chroma ? most : options.chroma, value[2]};
      if (grounds.contrast_of(color::luminance(shown)) < ratio * margin)
        return false;
    }
    return true;
  };
  if (enough(options.lightness))
    return options;
  double fails = options.lightness, holds = end == 0 ? options.stagger : 1 - options.stagger;
  constexpr int halvings = 7;
  for (int i = 0; i < halvings; ++i) {
    const double middle = (fails + holds) / 2;
    (enough(middle) ? holds : fails) = middle;
  }
  options.lightness = holds;
  return options;
}

// Fills `out`; the first color has `first_hue`, or the next hue that is allowed.
constexpr void categorize(std::span<hex> out, const category_options& options,
                          std::span<const hex> avoid) noexcept {
  constexpr int most = category_search::candidates;
  const int count = out.size() < std::size_t{most} ? static_cast<int>(out.size()) : most;
  category_search search(count, options, avoid);
  while (search.chosen[0] < most - 1 && search.barred[search.chosen[0]])
    ++search.chosen[0];
  // Each next color is the one farthest from those before it; two more rounds then move each
  // color to the best place the others leave.
  for (int k = 1; k < count; ++k)
    search.place(k, k);
  constexpr int rounds = 2;
  for (int round = 0; round < rounds; ++round)
    for (int k = 1; k < count; ++k)
      search.place(k, count);
  for (std::size_t k = 0; k < out.size(); ++k)
    out[k] = fitted(search.value[search.chosen[k % std::size_t{most}]]);
}
} // namespace detail

// N colors of equal rank and one lightness, none within `clear_of` degrees of the hue of a
// color to avoid (the "failed" red, say). The first N - 1 are not the answer for N - 1: ask
// for as many as you have. More than 72 repeat.
template <std::size_t N>
  requires(N >= 1)
[[nodiscard]] constexpr std::array<hex, N> categories(const category_options& options = {},
                                                      std::span<const hex> avoid = {}) noexcept {
  constexpr double lightness = 0.7, blue = 250;
  std::array<hex, N> out{};
  detail::categorize(out, options.settled(lightness, blue), avoid);
  return out;
}

// The same with three lightnesses a little apart, for a reader who has only the color to go
// by: about twice as far apart for the color blind, and no longer quite of one weight.
template <std::size_t N>
  requires(N >= 1)
[[nodiscard]] constexpr std::array<hex, N> distinct(category_options options = {},
                                                    std::span<const hex> avoid = {}) noexcept {
  if (options.stagger == 0)
    options.stagger = detail::usual_stagger;
  return categories<N>(options, avoid);
}

} // namespace vtr::theme
