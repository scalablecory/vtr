// Color theory in pieces, each usable without a theme and in a constant expression:
//
//   complement(0x6d28d9)                 // the color across the wheel
//   triad(0x6d28d9)[0]                   // a third of the way round
//   ramp<5>(0x6d28d9)                    // one hue from light to dark
//   readable(0xffb300, 0xffffff, 4.5)    // the nearest shade with that contrast
//   ink(0x6d28d9)                        // the text color for a fill
//
// Hues turn in Oklch, so a partner is as light as the color it came from; its chroma is cut
// where sRGB has less. Every result is a color the screen shows.
#pragma once

#include <array>
#include <cstddef>
#include <span>

#include <vtr/color/interpolate.hpp>
#include <vtr/theme/hex.hpp>

namespace vtr::theme {

// The color with its hue turned by `degrees`. A grey has no hue and stays as it is.
[[nodiscard]] constexpr hex turned(hex value, double degrees) noexcept {
  tone out = tone_of(value);
  if (out[1] == 0)
    return value;
  out[2] += degrees;
  return fitted(out);
}

// The color opposite: the strongest contrast of hue.
[[nodiscard]] constexpr hex complement(hex value) noexcept { return turned(value, 180); }
// How far a neighbour on the wheel is, here and in a theme's partner.
inline constexpr double neighbour_degrees = 30;
// The neighbours on both sides: calm, and of one family.
[[nodiscard]] constexpr std::array<hex, 2> analogous(hex value,
                                                     double degrees = neighbour_degrees) noexcept {
  return {turned(value, degrees), turned(value, -degrees)};
}
// The neighbours of the complement: contrast with less tension.
[[nodiscard]] constexpr std::array<hex, 2>
split_complement(hex value, double degrees = neighbour_degrees) noexcept {
  return {turned(value, 180 - degrees), turned(value, 180 + degrees)};
}
// The other two corners of a triangle.
[[nodiscard]] constexpr std::array<hex, 2> triad(hex value) noexcept {
  return {turned(value, 120), turned(value, 240)};
}
// The other three corners of a square.
[[nodiscard]] constexpr std::array<hex, 3> square(hex value) noexcept {
  return {turned(value, 90), turned(value, 180), turned(value, 270)};
}

namespace detail {
template <class Color>
constexpr Color mix_of(const Color& from, const Color& to, double part) noexcept {
  const auto between =
      color::mix(from.template as<color::oklab>(), to.template as<color::oklab>(), part);
  return Color::fitted(color::convert<color::oklch>(between));
}
} // namespace detail

// Two colors mixed in Oklab, 0 giving the first and 1 the second.
[[nodiscard]] constexpr hex mixed(hex from, hex to, double part) noexcept {
  return detail::mix_of(from, to, part);
}

// The color at another lightness, as a painter shades it. The hue and the chroma stay, with
// two exceptions on the way down: a yellow turns towards amber, because a dark yellow of the
// same hue reads as olive; and a pastel gains chroma, as if it had less white in it, because
// a dark pastel of the same chroma reads as dust.
[[nodiscard]] constexpr tone shaded(tone from, double lightness) noexcept {
  const double hue = from[2];
  tone out{lightness, from[1], hue};
  if (from[1] == 0 || lightness >= from[0])
    return out;
  constexpr double least_white = 0.6; // the lightness at which a pastel has gained all of it
  constexpr double most_gain = 3.5, strong = 0.16;
  if (from[1] < strong && from[0] > least_white) {
    const double now = lightness > least_white ? lightness : least_white;
    const double gain = from[0] < 1 ? (1 - now) / (1 - from[0]) : most_gain;
    out[1] *= gain < most_gain ? gain : most_gain;
    if (out[1] > strong)
      out[1] = strong;
  }
  constexpr double amber = 72;                                   // where a dark yellow is headed
  constexpr double first = 74, full = 88, last = 118, end = 134; // the hues that bend
  constexpr double depth = 0.42;                                 // of lightness, for the whole turn
  if (hue <= first || hue >= end)
    return out;
  const double weight =
      hue < full ? (hue - first) / (full - first) : (hue > last ? (end - hue) / (end - last) : 1.0);
  const double fallen = (from[0] - lightness) / depth;
  out[2] = hue + (amber - hue) * weight * (fallen < 1 ? fallen : 1.0);
  return out;
}

// One hue in N even steps of lightness, light to dark.
template <std::size_t N>
  requires(N >= 2)
[[nodiscard]] constexpr std::array<hex, N> ramp(hex value, double lightest = 0.96,
                                                double darkest = 0.24) noexcept {
  std::array<hex, N> out{};
  const tone from = tone_of(value);
  for (std::size_t i = 0; i < N; ++i)
    out[i] = fitted(shaded(from, lightest + (darkest - lightest) * static_cast<double>(i) /
                                                static_cast<double>(N - 1)));
  return out;
}

namespace detail {
// Whether white or black is readable on a fill.
template <class Color>
constexpr bool carries_text(const Color& fill, double ratio) noexcept {
  const auto light = light_of(fill);
  if constexpr (rounded_by_screens<Color>) {
    // One text for every screen.
    const double bytes = screens_of<Color>::in_bytes(fill);
    for (const double text : {1.0, 0.0})
      if (contrast_of(light, text) >= ratio && contrast_of(bytes, text) >= ratio)
        return true;
    return false;
  } else {
    return contrast_of(light, 1) >= ratio || contrast_of(light, 0) >= ratio;
  }
}

// The shade of `like` nearest to it that satisfies `enough`, darker or lighter; `likely` is
// the end (lightness 0 or 1) to prefer when both are as near, and to fall back on when
// neither end satisfies it. `enough` should hold from some lightness on towards an end; where
// it holds in several stretches, one of them is found. A color that already satisfies it is
// returned untouched. 11 halvings find it to 1/2000 of the lightness range, under one 8-bit step.
template <int Halvings = 11, class Color, class Enough>
constexpr Color nearest_shade(const Color& like, double likely, Enough enough) noexcept {
  if (enough(like))
    return like;
  const tone from = tone_of(like);
  const auto at = [&](double lightness) { return Color::fitted(shaded(from, lightness)); };
  Color best = at(likely);
  double best_move = 2;
  for (const double end : {likely, 1 - likely}) {
    // Towards the other end only what is nearer than the shade found towards the first.
    double fails = from[0];
    double holds = end > fails ? (fails + best_move < end ? fails + best_move : end)
                               : (fails - best_move > end ? fails - best_move : end);
    if (!enough(at(holds)))
      continue;
    for (int i = 0; i < Halvings; ++i) {
      const double middle = (fails + holds) / 2;
      (enough(at(middle)) ? holds : fails) = middle;
    }
    if (const double move = fmath::fabs(holds - from[0]); move < best_move)
      best_move = move, best = at(holds);
  }
  return best;
}

// The grounds of a color and the contrast it needs on each, with the luminance of the first
// few worked out once.
template <class Color>
class needed_contrasts {
public:
  static constexpr std::size_t kept = 8;

  constexpr needed_contrasts() = default;
  constexpr needed_contrasts(std::span<const Color> grounds, double ratio) noexcept {
    add(grounds, ratio);
  }

  // The same contrast on any number of grounds, which must outlive the object. At most `kept`
  // calls, as many as a rule has needs.
  constexpr void add(std::span<const Color> grounds, double ratio) noexcept {
    for (; !grounds.empty() && count_ < kept; grounds = grounds.subspan(1)) {
      if constexpr (rounded_by_screens<Color>)
        ground_[count_] = &grounds.front();
      light_[count_] = light_of(grounds.front());
      ratio_[count_++] = ratio;
    }
    if (!grounds.empty())
      more_[lists_++] = {grounds, ratio};
  }
  [[nodiscard]] constexpr bool empty() const noexcept { return count_ == 0; }
  // Whether something with this luminance, or what light_of gave, has every contrast, times
  // `margin`.
  template <class Light>
  [[nodiscard]] constexpr bool met_by(const Light& light, double margin = 1) const noexcept {
    return least_part(light, margin) >= margin;
  }
  // Whether a color has every contrast, on screens that round it too.
  [[nodiscard]] constexpr bool met_by_color(const Color& value) const noexcept {
    const auto light = light_of(value);
    if (!met_by(light))
      return false;
    if constexpr (rounded_by_screens<Color>) {
      for (std::size_t i = 0; i < count_; ++i)
        if (!has_contrast(*ground_[i], value, ratio_[i], contrast_of(light_[i], light)))
          return false;
      for (std::size_t i = 0; i < lists_; ++i)
        for (const Color& ground : more_[i].grounds)
          if (!has_contrast(ground, value, more_[i].ratio))
            return false;
    }
    return true;
  }
  // Where text on these grounds finds more contrast: 1 for lighter, 0 for darker.
  [[nodiscard]] constexpr double roomier_end() const noexcept {
    constexpr double all = 21; // no part is as much
    return least_part(1, all) >= least_part(0, all) ? 1 : 0;
  }

private:
  // The least contrast of something with this luminance, as a part of what is needed there. It
  // stops at one below `enough`.
  template <class Light>
  constexpr double least_part(const Light& light, double enough) const noexcept {
    double least = 22;
    for (std::size_t i = 0; i < count_; ++i)
      if (const double now = contrast_of(light_[i], light) / ratio_[i]; now < least)
        if (least = now; least < enough && enough < 21)
          return least;
    for (std::size_t i = 0; i < lists_; ++i)
      for (const Color& ground : more_[i].grounds)
        if (const double now = contrast_of(light_of(ground), light) / more_[i].ratio; now < least)
          least = now;
    return least;
  }

  // The grounds beyond those whose luminance is kept.
  struct list {
    std::span<const Color> grounds{};
    double ratio = 1;
  };
  list more_[kept]{};
  decltype(light_of(Color{})) light_[kept]{};
  double ratio_[kept]{};
  // The colors of light_, for the screens that round them; without such, nothing.
  const Color* ground_[rounded_by_screens<Color> ? kept : 1]{};
  std::size_t count_ = 0, lists_ = 0;
};

// What theme::readable and theme::ink give, for any type of color.
template <class Color>
constexpr Color readable_shade(const Color& like, std::span<const Color> grounds,
                               double ratio) noexcept {
  const needed_contrasts<Color> needed(grounds, ratio);
  return nearest_shade(like, needed.roomier_end(),
                       [&](const Color& value) { return needed.met_by_color(value); });
}
template <class Color>
constexpr Color ink_for(const Color& fill, double ratio) noexcept {
  const Color white(hex{0xffffff}), black(hex{0x000000});
  if (has_contrast(white, fill, ratio))
    return white;
  const tone from = tone_of(fill);
  constexpr double dark_lightness = 0.2, dark_chroma = 0.035;
  const Color dark =
      Color::fitted({dark_lightness, from[1] < dark_chroma ? from[1] : dark_chroma, from[2]});
  if (has_contrast(dark, fill, ratio))
    return dark;
  return contrast(white, fill) > contrast(black, fill) ? white : black;
}
} // namespace detail

// The shade of `like` nearest to it with a contrast of at least `ratio` on every ground:
// darker or lighter, whichever is the smaller step, and `like` itself when it has it already.
// When no shade reaches the ratio, the result is white or black, whichever comes closer.
[[nodiscard]] constexpr hex readable(hex like, std::span<const hex> grounds,
                                     double ratio = 4.5) noexcept {
  return detail::readable_shade(like, grounds, ratio);
}
[[nodiscard]] constexpr hex readable(hex like, hex ground, double ratio = 4.5) noexcept {
  return readable(like, std::span<const hex>(&ground, 1), ratio);
}

// The text color for a fill: white where white reaches the ratio, else nearly black in the
// fill's hue, else whichever of black and white has more contrast.
[[nodiscard]] constexpr hex ink(hex fill, double ratio = 4.5) noexcept {
  return detail::ink_for(fill, ratio);
}

} // namespace vtr::theme
