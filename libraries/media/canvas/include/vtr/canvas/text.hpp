// Text on a surface (surface.hpp) in the text grid's font (vtr-8x16,
// <vtr/text_grid/font_8x16.hpp>): UTF-8 drawn glyph by glyph, 8 by 16 pixels each at
// scale 1, each font pixel `scale` by `scale` pixels (1 to max_scale; others are taken as
// the nearer end), its set pixels in one colour over what the surface holds (no background
// is drawn, so text sits on any shape). A code point the font lacks, and an ill-formed
// byte, draw the font's U+FFFD. Text is clipped to the surface's clip, and shortened to a
// width with a closing ellipsis (U+2026) when asked. Header only, no allocation.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vtr/canvas/surface.hpp>
#include <vtr/text_grid/font_8x16.hpp>
#include <vtr/text_grid/glyph.hpp>
#include <vtr/text_grid/utf8.hpp>

namespace vtr::canvas {

// A glyph's size in pixels at scale 1.
inline constexpr std::int32_t glyph_width = text_grid::font_8x16::width;
inline constexpr std::int32_t glyph_height = text_grid::font_8x16::height;
// The largest scale text is drawn at.
inline constexpr std::int32_t max_scale = 16;

// How many glyphs `text` draws: one per code point, one per ill-formed sequence.
[[nodiscard]] constexpr std::int32_t glyph_count(std::string_view text) noexcept {
  std::int32_t n = 0;
  while (!text.empty()) {
    const text_grid::decoded d = text_grid::decode_utf8(text);
    text.remove_prefix(d.length);
    ++n;
  }
  return n;
}

// The width in pixels `text` takes at `scale`.
[[nodiscard]] constexpr std::int64_t text_width(std::string_view text,
                                                std::int32_t scale = 1) noexcept {
  return std::int64_t{glyph_count(text)} * glyph_width *
         std::clamp<std::int32_t>(scale, 1, max_scale);
}

// Draws glyph `id` in `ink` with its top left at (left, top), `scale` pixels a font pixel.
constexpr void draw_glyph(surface& on, std::int32_t left, std::int32_t top, text_grid::glyph_id id,
                          color ink, std::int32_t scale = 1) noexcept {
  scale = std::clamp<std::int32_t>(scale, 1, max_scale);
  const rect area = rect{left, top, glyph_width * scale, glyph_height * scale}.intersect(on.clip());
  if (area.empty() || id >= text_grid::font_8x16::glyph_count)
    return;
  const auto& rows = text_grid::font_8x16::glyphs[id];
  for (std::int32_t py = area.top; py < area.bottom(); ++py) {
    const std::uint8_t bits = rows[static_cast<std::size_t>((std::int64_t{py} - top) / scale)];
    if (bits == 0)
      continue;
    std::uint32_t* line = on.line(static_cast<std::uint32_t>(py));
    for (std::int32_t px = area.left; px < area.right(); ++px)
      if ((bits & (0x80u >> ((std::int64_t{px} - left) / scale))) != 0)
        line[px] = ink;
  }
}

// Draws `text` in `ink` with its first glyph's top left at (left, top) and returns the x
// after its last glyph (held inside 32 bits). With `max_width` above 0, text wider than
// that ends in an ellipsis within it (the glyphs that fit, then U+2026); a width under one
// glyph draws nothing.
constexpr std::int32_t draw_text(surface& on, std::int32_t left, std::int32_t top,
                                 std::string_view text, color ink, std::int32_t scale = 1,
                                 std::int32_t max_width = 0) noexcept {
  scale = std::clamp<std::int32_t>(scale, 1, max_scale);
  const std::int32_t step = glyph_width * scale;
  std::int32_t fit = -1; // glyphs to draw before the ellipsis; -1: all, no ellipsis
  if (max_width > 0 && text_width(text, scale) > max_width) {
    const std::int32_t slots = max_width / step;
    if (slots == 0)
      return left;
    fit = slots - 1;
  }
  std::int64_t x = left;
  const std::int32_t stop = on.clip().right(); // no glyph from here on is seen
  std::int32_t drawn = 0;
  while (!text.empty() && (fit < 0 || drawn < fit)) {
    const text_grid::decoded d = text_grid::decode_utf8(text);
    text.remove_prefix(d.length);
    if (x < stop)
      draw_glyph(on, static_cast<std::int32_t>(x), top, text_grid::glyph_index(d.code_point), ink,
                 scale);
    x += step;
    ++drawn;
  }
  if (fit >= 0) {
    if (x < stop)
      draw_glyph(on, static_cast<std::int32_t>(x), top, text_grid::glyph_index(0x2026), ink, scale);
    x += step;
  }
  return static_cast<std::int32_t>(std::min<std::int64_t>(x, INT32_MAX));
}

} // namespace vtr::canvas
