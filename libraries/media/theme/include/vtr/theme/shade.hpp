// A color as a style sheet writes it in Oklch, and nothing finer: decimals, five digits for
// lightness and chroma and three for the hue.
//
//   theme::shade(theme::hex(0x6d28d9)).css()   // oklch(0.49067 0.24123 292.581)
//
// So what a check reads of it is what is written. The digits suffice: each of the 16,777,216
// colors of 24 bits comes back from its decimals as itself, and what rounding to them moves is
// at most 0.27 of a step on a screen of 12 bits a channel in Rec. 2020 (0.22 of one of 10 bits
// in Display P3), where a whole step is already less than an eye can see.
#pragma once

#include <cstdint>
#include <string_view>

#include <vtr/theme/finding.hpp>
#include <vtr/theme/hex.hpp>

namespace vtr::theme {

// Oklch in whole steps of the last digit.
struct shade {
  static constexpr int lightness_unit = 100000, chroma_unit = 100000, hue_unit = 1000;

  std::int32_t lightness = 0; // of lightness_unit, which is white
  std::int32_t chroma = 0;    // of chroma_unit, rounded down, so that it stays in the gamut
  std::int32_t hue = 0;       // of hue_unit to a degree, below 360 degrees

  constexpr shade() = default;
  // Precondition: a lightness from 0 to 1, a chroma from 0 to 1 and a finite hue.
  constexpr explicit shade(const tone& exact) noexcept
      : lightness(static_cast<std::int32_t>(exact[0] * lightness_unit + 0.5)),
        // 0.018 times the unit is 1799.9999999999998 in binary, and means 1800.
        chroma(static_cast<std::int32_t>(exact[1] * chroma_unit + 1e-6)), hue(turn(exact[2])) {
    if (chroma == 0)
      hue = 0;
  }
  constexpr explicit shade(hex value) noexcept : shade(tone_of(value)) {}

  [[nodiscard]] static constexpr shade fitted(const tone& wanted) noexcept {
    return shade(detail::cut_to_srgb(wanted));
  }

  template <class Space, class T = double>
  [[nodiscard]] constexpr color::color<Space, T> as() const noexcept {
    return color::color_cast<T>(color::convert<Space>(exact()));
  }
  // The color that a screen of 8 bits shows for it.
  [[nodiscard]] constexpr hex rounded() const noexcept { return hex::rounded(exact()); }
  // "oklch(0.49067 0.24123 292.581)", without zeros at the end of a number.
  [[nodiscard]] constexpr bounded_text<32> css() const noexcept {
    bounded_text<32> out;
    out.add("oklch(");
    add(out, lightness, lightness_unit, 5);
    add(out.add(" "), chroma, chroma_unit, 5);
    add(out.add(" "), hue, hue_unit, 3);
    return out.add(")");
  }

  friend constexpr bool operator==(const shade&, const shade&) = default;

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
  static constexpr void add(bounded_text<32>& out, std::int32_t number, std::int32_t unit,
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

[[nodiscard]] constexpr tone tone_of(const shade& value) noexcept { return value.exact(); }

// The relative luminance of a color as an sRGB screen shows it, 0 to 1.
[[nodiscard]] constexpr double luminance(const shade& value) noexcept {
  return color::luminance(color::clip(value.as<color::srgb_linear>()));
}

} // namespace vtr::theme
