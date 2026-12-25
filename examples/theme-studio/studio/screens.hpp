// Colors for the kinds of screen: which of a theme's colors one has, and how the page writes a
// color so that this screen shows it, to whoever's eyes.
#pragma once

#include <optional>
#include <string_view>

#include <vtr/theme/derive.hpp>
#include <vtr/theme/finding.hpp>
#include <vtr/theme/given.hpp>

namespace studio {

namespace color = vtr::color;
namespace theme = vtr::theme;

// A color without what 24 bits round off, when it was given so.
[[nodiscard]] constexpr theme::tone exactly(const theme::given_color& value) noexcept {
  return value.fine ? value.exact.exact() : theme::tone_of(value.value);
}

// The color that a role has on a screen with the colors of `on`: of the theme for that gamut, or
// of its widest where the theme has none for it. One that is sRGB's comes as the hex it is.
[[nodiscard]] std::optional<theme::given_color>
color_on(const theme::wide_palette& colors, theme::gamut on, const theme::role& who) noexcept;

// "sRGB", "P3", "Rec. 2020".
[[nodiscard]] constexpr std::string_view name_of(theme::gamut which) noexcept {
  return which == theme::gamut::srgb ? "sRGB" : which == theme::gamut::p3 ? "P3" : "Rec. 2020";
}

// The color as CSS on a screen with the colors of `on`: itself, or the nearest there. To eyes
// other than most people's a color of sRGB is one of the whole screen, since they may see it as
// one that sRGB does not have. A `sample` is what the library measures its findings with, and a
// part of a `gradient` goes through view.hpp.
enum class shown_as { sample, gradient };
[[nodiscard]] theme::bounded_text<64> as_shown(const theme::tone& wanted, theme::gamut on,
                                               theme::vision who,
                                               shown_as what = shown_as::sample) noexcept;

} // namespace studio
