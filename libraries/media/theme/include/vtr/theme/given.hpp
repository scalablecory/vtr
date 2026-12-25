// A color as someone gives it to a recipe:
//
//   theme::from(0x6d28d9)                                // 24 bits of sRGB, as everywhere
//   theme::from(theme::p3(0x00c26e))                     // 24 bits of Display P3
//   theme::from(theme::rec2020(0x20c04a))                // 24 bits of Rec. 2020
//   theme::from(theme::oklch(0.70165, 0.22602, 158.12))  // as a style sheet writes it
//   theme::from(color::color<color::display_p3>{0, 0.76f, 0.43f})  // any space of `color`
//
// A color that sRGB does not have gives the theme more versions of itself, one for each kind of
// screen up to the first that has all the colors given (wide.hpp). A color that Rec. 2020 does
// not have either is refused by the check of the recipe.
#pragma once

#include <cstdint>
#include <type_traits>

#include <vtr/theme/hex.hpp>
#include <vtr/theme/shade.hpp>

namespace vtr::theme {

namespace detail {
template <class Space>
constexpr bool has(const color::color<Space, double>& shown, double slack) noexcept {
  for (const double v : shown.c)
    if (!(v >= -slack && v <= 1 + slack))
      return false;
  return true;
}
// The color of a gamut that is nearest to any other, as CSS Color 4 finds it.
template <class Gamut>
constexpr basic_shade<Gamut> nearest_in(const tone& of) noexcept {
  return basic_shade<Gamut>::fitted(color::convert<color::oklch>(color::gamut_map<Gamut>(of)));
}
} // namespace detail

// See the top of this file. The members are for code that shows or edits a recipe.
struct given_color {
  hex value{};                // the color, or the nearest that sRGB has
  shade exact{};              // when `fine`, the color itself, of whichever gamut
  bool fine = false;          // given as more than 24 bits of sRGB
  gamut widest = gamut::srgb; // the first gamut that has it

  constexpr given_color() = default;
  constexpr given_color(hex code) : value(code) {}
  constexpr given_color(std::uint32_t rrggbb) : value(rrggbb) {}
  template <class Space, class T>
  constexpr given_color(const color::color<Space, T>& any)
      : given_color(color::convert<color::oklch>(color::color_cast<double>(any))) {}
  template <class Gamut>
  constexpr given_color(const basic_shade<Gamut>& any) : given_color(any.exact()) {}
  constexpr given_color(const tone& any) : fine(true) {
    constexpr double rounding = 1e-6;
    // Written so that a number that is none is not a color.
    if (!(any[0] >= -rounding && any[0] <= 1 + rounding && any[1] >= 0 && any[1] <= 1 &&
          fmath::fabs(any[2]) < 1e6)) {
      set_none(any);
      return;
    }
    const double lightness = any[0] < 0 ? 0 : (any[0] > 1 ? 1 : any[0]);
    constexpr double trace = 1e-4; // of a grey, as in tone_of
    exact = shade(tone{lightness, any[1] < trace ? 0 : any[1], any[2]});
    const tone kept = exact.exact();
    // What rounding to 8 bits forgives, for the color that has to be a hex.
    if (const auto shown = color::convert<color::srgb>(kept); detail::has(shown, 0.5 / 255)) {
      value = hex{color::encode<color::b8g8r8x8>(shown)};
      return;
    }
    constexpr double slack = 1e-4;
    if (detail::has(color::convert<color::display_p3>(kept), slack))
      widest = gamut::p3;
    else if (detail::has(color::convert<color::rec2020>(kept), slack))
      widest = gamut::rec2020;
    else {
      set_none(kept);
      return;
    }
    value = detail::nearest_in<color::srgb>(kept).rounded();
  }

  // As a theme of this type of color has it: the color, or the nearest of that gamut.
  template <class Color>
  [[nodiscard]] constexpr Color in() const noexcept {
    if constexpr (requires { typename Color::space; }) {
      using space = typename Color::space;
      if (!fine)
        return Color(value);
      return widest > detail::gamut_of<space> ? detail::nearest_in<space>(exact.exact())
                                              : Color(exact);
    } else if constexpr (std::is_constructible_v<Color, const given_color&>) {
      return Color(*this);
    } else {
      return Color(value);
    }
  }

  // As a style sheet writes it: "#6d28d9" or "oklch(0.70165 0.22602 158.12)".
  [[nodiscard]] constexpr bounded_text<32> css() const noexcept {
    return fine ? exact.css() : bounded_text<32>().add(value.css());
  }

private:
  constexpr void set_none(const tone& of) noexcept {
    widest = gamut::none;
    value = detail::nearest_in<color::srgb>(of).rounded();
    exact = shade(detail::nearest_in<color::rec2020>(of));
  }
};

// 0xrrggbb of Display P3, the space of most phones and of many screens.
[[nodiscard]] constexpr given_color p3(std::uint32_t rrggbb) {
  return color::decode<color::b8g8r8x8, color::display_p3, double>(hex(rrggbb).code);
}
// 0xrrggbb of ITU-R BT.2020, with the transfer function of its recommendation.
[[nodiscard]] constexpr given_color rec2020(std::uint32_t rrggbb) {
  return color::decode<color::b8g8r8x8, color::rec2020, double>(hex(rrggbb).code);
}
// Lightness 0 to 1, chroma, and hue in degrees, kept with the digits of a shade.
[[nodiscard]] constexpr given_color oklch(double lightness, double chroma, double hue) {
  return tone{lightness, chroma, hue};
}

} // namespace vtr::theme
