// A color as a style sheet writes it in Oklch, and nothing finer: decimals, five digits for
// lightness and chroma and three for the hue.
//
//   theme::shade(theme::hex(0x6d28d9)).css()   // oklch(0.49067 0.24123 292.581)
//
// So what a check reads of it is what is written. The digits suffice: each of the 16,777,216
// colors of 24 bits comes back from its decimals as itself, and what rounding to them moves is
// at most 0.27 of a step on a screen of 12 bits a channel in Rec. 2020 (0.22 of one of 10 bits
// in Display P3), where a whole step is already less than an eye can see.
//
// `shade` is a color of sRGB, `p3_shade` one of Display P3, and `rec2020_shade` one of
// Rec. 2020. A program that draws by itself takes them in any space and with any precision:
// value.as<color::display_p3, float>().
#pragma once

#include <cstdint>
#include <string_view>

#include <vtr/theme/finding.hpp>
#include <vtr/theme/hex.hpp>

namespace vtr::theme {

// The kinds of screen that a theme is made for, each with all the colors of the one before;
// `none` is of a color that no screen has.
enum class gamut { srgb, p3, rec2020, none };

namespace detail {
template <class Space>
inline constexpr gamut gamut_of = gamut::none;
template <>
inline constexpr gamut gamut_of<color::srgb> = gamut::srgb;
template <>
inline constexpr gamut gamut_of<color::display_p3> = gamut::p3;
template <>
inline constexpr gamut gamut_of<color::rec2020> = gamut::rec2020;
} // namespace detail

// Oklch in whole steps of the last digit, for a screen with the colors of `Gamut`:
// color::srgb, color::display_p3 or color::rec2020.
template <class Gamut>
struct basic_shade {
  static_assert(detail::gamut_of<Gamut> != gamut::none, "a gamut that screens have");
  using space = Gamut;
  static constexpr int lightness_unit = 100000, chroma_unit = 100000, hue_unit = 1000;

  std::int32_t lightness = 0; // of lightness_unit, which is white
  std::int32_t chroma = 0;    // of chroma_unit, rounded down, so that it stays in the gamut
  std::int32_t hue = 0;       // of hue_unit to a degree, below 360 degrees

  constexpr basic_shade() = default;
  // Precondition: a lightness from 0 to 1, a chroma from 0 to 1 and a finite hue.
  constexpr explicit basic_shade(const tone& exact) noexcept
      : lightness(static_cast<std::int32_t>(exact[0] * lightness_unit + 0.5)),
        // 0.018 times the unit is 1799.9999999999998 in binary, and means 1800.
        chroma(static_cast<std::int32_t>(exact[1] * chroma_unit + 1e-6)), hue(turn(exact[2])) {
    if (chroma == 0)
      hue = 0;
  }
  constexpr explicit basic_shade(hex value) noexcept : basic_shade(tone_of(value)) {}
  // The same color, for other screens.
  template <class Other>
  constexpr explicit basic_shade(const basic_shade<Other>& value) noexcept
      : lightness(value.lightness), chroma(value.chroma), hue(value.hue) {}

  [[nodiscard]] static constexpr basic_shade fitted(const tone& wanted) noexcept {
    return basic_shade(detail::cut_to<Gamut>(wanted));
  }

  template <class Space, class T = double>
  [[nodiscard]] constexpr color::color<Space, T> as() const noexcept {
    return color::color_cast<T>(color::convert<Space>(exact()));
  }
  // The color that an sRGB screen of 8 bits shows for it.
  [[nodiscard]] constexpr hex rounded() const noexcept { return hex::rounded(exact()); }
  // "oklch(0.49067 0.24123 292.581)", without zeros at the end of a number.
  [[nodiscard]] constexpr bounded_text<32> css() const noexcept {
    bounded_text<32> out;
    out.add("oklch(");
    write(out, " ");
    return out.add(")");
  }
  // The three numbers, for a text of another form.
  template <std::size_t Most>
  constexpr void write(bounded_text<Most>& out, std::string_view between) const noexcept {
    add(out, lightness, lightness_unit, 5);
    add(out.add(between), chroma, chroma_unit, 5);
    add(out.add(between), hue, hue_unit, 3);
  }

  friend constexpr bool operator==(const basic_shade&, const basic_shade&) = default;
  // As C++ gives the color to a recipe, for the text of a finding.
  template <std::size_t Most>
  friend constexpr bounded_text<Most>& add_given(bounded_text<Most>& out,
                                                 const basic_shade& value) noexcept {
    value.write(out.add("theme::oklch("), ", ");
    return out.add(")");
  }

  [[nodiscard]] constexpr tone exact() const noexcept {
    return {static_cast<double>(lightness) / lightness_unit,
            static_cast<double>(chroma) / chroma_unit, static_cast<double>(hue) / hue_unit};
  }

private:
  static constexpr std::int32_t turn(double degrees) noexcept {
    constexpr std::int32_t whole = 360 * hue_unit;
    const auto whole_turns = static_cast<std::int64_t>(degrees / 360);
    double left = degrees - static_cast<double>(whole_turns) * 360;
    if (left < 0)
      left += 360;
    return static_cast<std::int32_t>(left * hue_unit + 0.5) % whole;
  }
  template <std::size_t Most>
  static constexpr void add(bounded_text<Most>& out, std::int32_t number, std::int32_t unit,
                            int digits) noexcept {
    out.add_number(static_cast<std::uint64_t>(number / unit));
    std::int32_t rest = number % unit;
    if (rest == 0)
      return;
    for (; rest % 10 == 0; rest /= 10)
      --digits;
    out.add(".").add_number(static_cast<std::uint64_t>(rest), static_cast<std::size_t>(digits));
  }
};
using shade = basic_shade<color::srgb>;
using p3_shade = basic_shade<color::display_p3>;
using rec2020_shade = basic_shade<color::rec2020>;

template <class Gamut>
[[nodiscard]] constexpr tone tone_of(const basic_shade<Gamut>& value) noexcept {
  return value.exact();
}

// The relative luminance of a color on a screen that has it, 0 to 1.
template <class Gamut>
[[nodiscard]] constexpr double luminance(const basic_shade<Gamut>& value) noexcept {
  using linear = color::rgb_linear<typename Gamut::definition>;
  return color::luminance(color::clip(value.template as<linear>()));
}

namespace detail {
// The luminance of a wide color on a screen that has it, and on each that says so and shows a
// narrower gamut, where every channel ends at what the screen has.
template <int Count>
struct lights {
  double on[Count]{};
};
// The least contrast of the kinds of screen, so that text is readable on all of them.
template <int Count>
constexpr double contrast_of(const lights<Count>& one, const lights<Count>& other) noexcept {
  double least = contrast_of(one.on[0], other.on[0]);
  for (int i = 1; i < Count; ++i)
    if (const double now = contrast_of(one.on[i], other.on[i]); now < least)
      least = now;
  return least;
}
// On white or black, which are the same everywhere.
template <int Count>
constexpr double contrast_of(const lights<Count>& one, double other) noexcept {
  double least = contrast_of(one.on[0], other);
  for (int i = 1; i < Count; ++i)
    if (const double now = contrast_of(one.on[i], other); now < least)
      least = now;
  return least;
}

template <class Color>
inline constexpr bool is_wide_color = false;
template <class Gamut>
inline constexpr bool is_wide_color<basic_shade<Gamut>> = gamut_of<Gamut> > gamut::srgb;

// A wide color in the bytes of sRGB: what a page, a picture or a screen without its gamut makes
// of it, each channel cut and then rounded to 8 bits.
template <class Color>
struct cut_to_bytes {
  // Rounding moves a luminance plus 0.05 by less than 0.8 %, and so a contrast by at most 1.6 %.
  static constexpr double room = 1.02;
  static constexpr double in_bytes(const Color& value) noexcept {
    return luminance(value.rounded());
  }
};

template <>
struct screens_of<p3_shade> : cut_to_bytes<p3_shade> {
  using linear = color::display_p3_linear;
  static constexpr lights<2> light(const p3_shade& value) noexcept {
    const auto exact = value.as<color::srgb_linear>();
    return {{color::luminance(exact), color::luminance(color::clip(exact))}};
  }
};
template <>
struct screens_of<rec2020_shade> : cut_to_bytes<rec2020_shade> {
  using linear = color::rec2020_linear;
  static constexpr lights<3> light(const rec2020_shade& value) noexcept {
    const auto exact = value.as<color::srgb_linear>();
    return {{color::luminance(exact),
             color::luminance(color::clip(color::convert<color::display_p3_linear>(exact))),
             color::luminance(color::clip(exact))}};
  }
};
} // namespace detail

} // namespace vtr::theme
