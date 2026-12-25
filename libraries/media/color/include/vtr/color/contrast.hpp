// Contrast of two colors as WCAG 2 defines it ("contrast ratio" and "relative luminance",
// https://www.w3.org/TR/WCAG22/#dfn-contrast-ratio): 1 for two equal colors, 21 for black
// on white, the same whichever of the two is the text. WCAG asks for 4.5 between text and
// its background, 3 for large text and for the parts of a control or a chart, 7 for its
// highest level (criteria 1.4.3, 1.4.11, 1.4.6).
#pragma once

#include <vtr/color/convert.hpp>

namespace vtr::color {

// The Y of a color's XYZ under D65, from 0 for black to 1 for white: WCAG's relative
// luminance. WCAG prints the coefficients of red, green and blue to four digits; here they
// are the sRGB primaries' own, which moves a ratio by less than 0.001.
template <class S, class T>
  requires convertible<S, xyz<d65>>
[[nodiscard]] constexpr double luminance(const color<S, T>& of) noexcept {
  return convert<xyz<d65>>(color_cast<double>(of))[1];
}

// The ratio of two luminances, in either order. Luminances below 0 (a color outside its
// gamut) are the caller's to avoid.
[[nodiscard]] constexpr double contrast_of_luminance(double one, double other) noexcept {
  constexpr double flare = 0.05; // the light a screen reflects, as WCAG assumes it
  return one > other ? (one + flare) / (other + flare) : (other + flare) / (one + flare);
}

// WCAG 2's contrast ratio of two colors, in either order; they may be in different spaces.
template <class A, class B, class T, class U>
  requires convertible<A, xyz<d65>> && convertible<B, xyz<d65>>
[[nodiscard]] constexpr double contrast(const color<A, T>& one, const color<B, U>& other) noexcept {
  return contrast_of_luminance(luminance(one), luminance(other));
}

} // namespace vtr::color
