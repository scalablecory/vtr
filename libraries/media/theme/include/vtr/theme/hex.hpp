// One color of a theme: the 24 bits that reach the screen. A theme computes in Oklch and
// checks what it rounded to, so the color that passed is the color that shows, in a pixel,
// in a style sheet and in the message of a failed check.
#pragma once

#include <concepts>
#include <cstdint>
#include <type_traits>

#include <vtr/color/contrast.hpp>
#include <vtr/color/convert.hpp>
#include <vtr/color/difference.hpp>
#include <vtr/color/format.hpp>
#include <vtr/color/gamut.hpp>
#include <vtr/color/gamut_edge.hpp>
#include <vtr/color/hex.hpp>
#include <vtr/color/vision.hpp>

namespace vtr::theme {

using color::vision;

// Lightness 0 to 1, chroma from 0 for a grey, hue in degrees: Oklch in double.
using tone = color::color<color::oklch, double>;

namespace detail {
// Not constexpr: a constant expression that calls it stops, and its name is the message.
inline void a_color_has_six_digits() {}
} // namespace detail

// An sRGB color as 0xrrggbb. A plain number converts to it.
struct hex {
  std::uint32_t code = 0;

  constexpr hex() = default;
  // A number above 0xffffff does not compile in a constant expression; at run time its
  // upper bits are dropped.
  constexpr hex(std::uint32_t rrggbb) : code(rrggbb & 0xffffff) {
    if (std::is_constant_evaluated() && rrggbb > 0xffffff)
      detail::a_color_has_six_digits();
  }

  // The color in any space, for more arithmetic: value.as<color::oklch>().
  template <class Space, class T = double>
  [[nodiscard]] constexpr color::color<Space, T> as() const noexcept {
    return color::convert<Space>(color::decode<color::b8g8r8x8, color::srgb, T>(code));
  }
  // The word of a framebuffer: value.pixel<color::b8g8r8x8>().
  template <color::pixel_format Format>
  [[nodiscard]] constexpr typename Format::word pixel() const noexcept {
    return color::encode<Format>(color::decode<color::b8g8r8x8, color::srgb, double>(code));
  }
  // "#rrggbb".
  [[nodiscard]] constexpr color::hex_text css() const noexcept { return color::to_hex(code); }

  // What theme::fitted gives. A theme's compiler is written for any type of color that has
  // this, as<Space>(), css(), tone_of and luminance, and that a hex converts to.
  [[nodiscard]] static constexpr hex fitted(tone wanted) noexcept;
  // The color of a tone that sRGB has.
  [[nodiscard]] static constexpr hex rounded(const tone& exact) noexcept {
    return hex{color::encode<color::b8g8r8x8>(color::convert<color::srgb>(exact))};
  }

  friend constexpr bool operator==(hex, hex) = default;
};

namespace detail {
// A tone with the lightness and the hue as asked, and the chroma cut to what the gamut has
// there.
template <class Gamut>
constexpr tone cut_to(tone wanted) noexcept {
  const double lightness = wanted[0] < 0 ? 0 : (wanted[0] > 1 ? 1 : wanted[0]);
  if (wanted[1] > 0)
    wanted[1] = color::max_chroma<Gamut>(lightness, wanted[2], wanted[1]);
  wanted[0] = lightness;
  return wanted;
}
constexpr tone cut_to_srgb(const tone& wanted) noexcept { return cut_to<color::srgb>(wanted); }

template <class Color>
concept shown_color = requires(tone wanted) {
  { Color::fitted(wanted) } -> std::same_as<Color>;
};
} // namespace detail

constexpr hex hex::fitted(tone wanted) noexcept { return rounded(detail::cut_to_srgb(wanted)); }

// A color as lightness, chroma and hue. A grey has chroma 0 and hue 0, without the traces
// that rounding leaves.
[[nodiscard]] constexpr tone tone_of(hex value) noexcept {
  tone out = value.as<color::oklch>();
  constexpr double trace = 1e-4;
  if (out[1] < trace)
    out[1] = out[2] = 0;
  return out;
}

// The color a screen shows for a tone: the lightness and the hue as asked, the chroma cut to
// what sRGB has there.
[[nodiscard]] constexpr hex fitted(tone wanted) noexcept { return hex::fitted(wanted); }

// The relative luminance of a color as shown, 0 to 1.
[[nodiscard]] constexpr double luminance(hex value) noexcept {
  return color::luminance(color::decode<color::b8g8r8x8, color::srgb, double>(value.code));
}

// WCAG 2's contrast ratio, 1 to 21, of the two colors as shown.
[[nodiscard]] constexpr double contrast(hex one, hex other) noexcept {
  return color::contrast_of_luminance(luminance(one), luminance(other));
}

namespace detail {
// The screens that a type of color is for: sRGB ones, unless it has a wider gamut (shade.hpp).
template <class Color>
struct screens_of {
  using linear = color::srgb_linear; // the space whose colors they show
  static constexpr double light(const Color& value) noexcept { return luminance(value); }
};
// What the checks read of a color's light: its luminance, or for a wide color one for each
// kind of screen.
template <class Color>
constexpr auto light_of(const Color& value) noexcept {
  return screens_of<Color>::light(value);
}
constexpr double contrast_of(double one, double other) noexcept {
  return color::contrast_of_luminance(one, other);
}
// Whether a color is written finer than the bytes that screens of 8 bits get of it (a wide one).
// A contrast must hold for those bytes too, and they are much work: the light of one that has
// `room` times what is needed decides alone.
template <class Color>
concept rounded_by_screens = requires(const Color& value) {
  screens_of<Color>::in_bytes(value);
  screens_of<Color>::room;
};
} // namespace detail

// The same for two colors of another type.
template <detail::shown_color Color>
[[nodiscard]] constexpr double contrast(const Color& one, const Color& other) noexcept {
  using detail::contrast_of; // and what a wide color has of its own
  const double exact = contrast_of(detail::light_of(one), detail::light_of(other));
  if constexpr (detail::rounded_by_screens<Color>) {
    using screens = detail::screens_of<Color>;
    const double rounded = contrast_of(screens::in_bytes(one), screens::in_bytes(other));
    return rounded < exact ? rounded : exact;
  }
  return exact;
}

namespace detail {
// Whether two colors have a contrast of `needed`, given that of their light_of.
template <class Color>
constexpr bool has_contrast(const Color& one, const Color& other, double needed,
                            double of_light) noexcept {
  if constexpr (rounded_by_screens<Color>)
    if (of_light >= needed && of_light < needed * screens_of<Color>::room)
      return contrast_of(screens_of<Color>::in_bytes(one), screens_of<Color>::in_bytes(other)) >=
             needed;
  return of_light >= needed;
}
template <class Color>
constexpr bool has_contrast(const Color& one, const Color& other, double needed) noexcept {
  return has_contrast(one, other, needed, contrast_of(light_of(one), light_of(other)));
}
} // namespace detail

// The color as `who` sees it on the screen.
[[nodiscard]] constexpr hex seen_by(hex value, vision who) noexcept {
  const auto light = color::decode<color::b8g8r8x8, color::srgb, double>(value.code);
  return hex{color::encode<color::b8g8r8x8>(color::clip(color::simulate(light, who)))};
}

namespace detail {
// Where a color lies in Oklab as `who` sees it on a screen with the gamut of `Linear`.
template <class Linear = color::srgb_linear>
constexpr color::color<color::oklab, double>
sight(const color::color<color::srgb_linear, double>& light, vision who) noexcept {
  if (who == vision::normal)
    return color::convert<color::oklab>(light);
  return color::convert<color::oklab>(
      color::clip(color::convert<Linear>(color::simulate(light, who))));
}
template <class Color>
constexpr color::color<color::oklab, double> sight_of(const Color& value, vision who) noexcept {
  return sight<typename screens_of<Color>::linear>(value.template as<color::srgb_linear>(), who);
}
// The same on screen 0, which has the colors of the type, or on 1, which cuts them to sRGB.
template <class Color>
constexpr color::color<color::oklab, double>
sight_on(int screen, const color::color<color::srgb_linear, double>& light, vision who) noexcept {
  if (screen == 1)
    return sight(color::clip(light), who);
  return sight<typename screens_of<Color>::linear>(light, who);
}

// The same for every vision, worked out once for a color compared with many: on screen 0 of
// sight_on, or with two `Screens` on both, one after the other.
template <int Screens>
struct sights_on {
  static constexpr int kinds = 4, count = kinds * Screens;
  static constexpr vision each[kinds] = {vision::normal, vision::protan, vision::deutan,
                                         vision::tritan};

  color::color<color::oklab, double> by[count]{};

  constexpr sights_on() = default;
  constexpr explicit sights_on(const color::color<color::srgb_linear, double>& light) noexcept
    requires(Screens == 1)
  {
    for (int i = 0; i < kinds; ++i)
      by[i] = sight(light, each[i]);
  }
  template <shown_color Color>
  constexpr explicit sights_on(const Color& value) noexcept {
    const auto light = value.template as<color::srgb_linear>();
    for (int i = 0; i < count; ++i)
      by[i] = sight_on<Color>(i / kinds, light, each[i % kinds]);
  }
};
using sights = sights_on<1>;

// The distance to the vision that tells the two apart worst.
constexpr double least_distance(const sights& a, const sights& b) noexcept {
  double least = 2;
  for (int i = 0; i < sights::kinds; ++i)
    if (const double now = color::delta_e_ok(a.by[i], b.by[i]); now < least)
      least = now;
  return least;
}
} // namespace detail

// The distance of two colors in Oklab as `who` sees them. About 0.02 can just be seen side by
// side; black and white are 1 apart.
[[nodiscard]] constexpr double difference(hex one, hex other,
                                          vision who = vision::normal) noexcept {
  return color::delta_e_ok(detail::sight(one.as<color::srgb_linear>(), who),
                           detail::sight(other.as<color::srgb_linear>(), who));
}

template <detail::shown_color Color>
[[nodiscard]] constexpr double difference(const Color& one, const Color& other,
                                          vision who = vision::normal) noexcept {
  return color::delta_e_ok(detail::sight_of(one, who), detail::sight_of(other, who));
}

// The same to the vision that tells the two apart worst.
[[nodiscard]] constexpr double least_difference(hex one, hex other) noexcept {
  return detail::least_distance(detail::sights(one), detail::sights(other));
}

} // namespace vtr::theme
