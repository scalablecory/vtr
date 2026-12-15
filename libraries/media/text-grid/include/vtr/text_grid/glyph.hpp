// Glyph lookup in the text grid's font (vtr-8x16, font_8x16.hpp): a code point's glyph,
// or the font's U+FFFD for one the font lacks. Printable ASCII is direct (glyphs 0 to 94
// are U+0020 to U+007E); the rest is a binary search of the font's sorted code points.
// Header only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/text_grid/font_8x16.hpp>

namespace vtr::text_grid {

// A glyph's index in font_8x16::glyphs. The grid keeps one byte per cell for it.
using glyph_id = std::uint8_t;
static_assert(font_8x16::glyph_count <= 256, "a glyph_id is one byte");

// The glyph that draws `cp`: font_8x16::replacement for a code point the font lacks
// (controls included: the font has none).
[[nodiscard]] constexpr glyph_id glyph_index(char32_t cp) noexcept {
  if (cp >= 0x20 && cp <= 0x7e)
    return static_cast<glyph_id>(cp - 0x20);
  std::size_t lo = 95, hi = font_8x16::glyph_count; // the rest, ascending
  while (lo < hi) {
    const std::size_t mid = lo + (hi - lo) / 2;
    if (font_8x16::code_points[mid] < cp)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < font_8x16::glyph_count && font_8x16::code_points[lo] == cp)
    return static_cast<glyph_id>(lo);
  return static_cast<glyph_id>(font_8x16::replacement);
}

} // namespace vtr::text_grid
