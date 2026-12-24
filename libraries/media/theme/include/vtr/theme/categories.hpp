// Colors for things of equal rank: the series of a chart, the lanes of a display.
//
//   constexpr auto series = categories<6>({.lightness = 0.7});
//   constexpr auto lanes = categories<8>({.stagger = 0});      // exactly one lightness
//
// The colors share one chroma and one lightness, or a narrow band of it, so none looks more
// important; their hues are placed to make the two most alike as different as possible, to
// normal vision and to protan, deutan and tritan vision together.
//
// Hue alone cannot do that for many colors: someone without red or green cones sees little
// more than blue against yellow. With one lightness and a chroma of 0.12, four colors keep an
// Oklab difference of 0.08 for everyone, six 0.044 and eight 0.031. A stagger of 0.05 in
// lightness doubles the last two, so sets of more than four have it unless told otherwise.
// Past eight, use a label or a shape.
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
  double stagger = -1;   // of lightness, up and down; 0 for exactly one lightness; below 0 for
                         // the usual: none for up to four colors, 0.05 for more
  double first_hue = -1; // below 0 for the usual: a blue, or the hue of a theme's brand
  double clear_of = 18;  // degrees kept from the hue of each color to avoid
  // What the check of a theme asks between each two of them, to every vision. The usual
  // options reach it for up to eight; one lightness reaches it for up to four.
  double least_apart = 0.04;

  // The options for `count` colors with nothing left open.
  [[nodiscard]] constexpr category_options settled_for(int count, double usual_lightness,
                                                       double usual_hue) const noexcept {
    constexpr int most_level = 4;
    constexpr double usual_stagger = 0.05;
    category_options out = *this;
    if (lightness <= 0)
      out.lightness = usual_lightness;
    if (stagger < 0)
      out.stagger = count > most_level ? usual_stagger : 0;
    if (first_hue < 0)
      out.first_hue = usual_hue;
    return out;
  }
};

namespace detail {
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
  bool barred[candidates]{}; // too near a hue to avoid
  // Squared distances in Oklab; float, for the size of the object.
  float apart[candidates][candidates]{};
  int chosen[candidates]{};

  constexpr category_search(const category_options& options, std::span<const hex> avoid) noexcept {
    const bool level = options.stagger == 0;
    const int hues = level ? candidates : candidates / 3;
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
    }
    if (constexpr double shortfall = 0.75; chroma < options.chroma)
      chroma = chroma / shortfall < options.chroma ? chroma / shortfall : options.chroma;
    double seen[candidates][12]{}; // Oklab for each of the four visions
    for (int i = 0; i < candidates; ++i) {
      value[i][1] = most[i] < chroma ? most[i] : chroma;
      const sights each(color::convert<color::srgb_linear>(value[i]));
      for (int who = 0; who < sights::kinds; ++who)
        for (int k = 0; k < 3; ++k)
          seen[i][3 * who + k] = each.by[who].c[static_cast<std::size_t>(k)];
    }
    for (int i = 0; i < candidates; ++i)
      for (int j = 0; j < i; ++j) {
        double least = 4;
        for (int at = 0; at < 12; at += 3) {
          const double x = seen[i][at] - seen[j][at], y = seen[i][at + 1] - seen[j][at + 1],
                       z = seen[i][at + 2] - seen[j][at + 2];
          if (const double sum = x * x + y * y + z * z; sum < least)
            least = sum;
        }
        apart[i][j] = apart[j][i] = static_cast<float>(least);
      }
    for (const hex other : avoid)
      if (const tone t = tone_of(other); t[1] > 0)
        for (int i = 0; i < candidates; ++i)
          if (hue_distance(t[2], value[i][2]) < options.clear_of)
            barred[i] = true;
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
};

// The options with their lightness moved, no further than it takes, to where the whole set has
// the contrast on the grounds. All move together: moved one by one, two could become one.
constexpr category_options settled(category_options options, const lit_grounds& grounds,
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
  category_search search(options, avoid);
  constexpr int most = category_search::candidates;
  const int count = out.size() < std::size_t{most} ? static_cast<int>(out.size()) : most;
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

// N colors of equal rank, none within `clear_of` degrees of the hue of a color to avoid (the
// "failed" red, say). The first N - 1 are not the answer for N - 1: ask for as many as you
// have. More than 72 repeat.
template <std::size_t N>
  requires(N >= 1)
[[nodiscard]] constexpr std::array<hex, N> categories(const category_options& options = {},
                                                      std::span<const hex> avoid = {}) noexcept {
  constexpr double lightness = 0.7, blue = 250;
  std::array<hex, N> out{};
  detail::categorize(out, options.settled_for(static_cast<int>(N), lightness, blue), avoid);
  return out;
}

} // namespace vtr::theme
