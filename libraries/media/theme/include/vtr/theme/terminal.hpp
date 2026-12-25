// The nearest colors a terminal has, for a console that shows the same theme:
//
//   constexpr int n = theme::terminal256(night[accent]);              // SGR 38;5;n
//   constexpr int k = theme::nearest(night[accent], theme::xterm16);  // SGR 30 + k, 82 + k
//
// The first 16 colors of a terminal are whatever its user chose, so a color picked among them
// is a guess; the other 240 are the same everywhere. A terminal that takes 24 bits needs
// neither: write the theme's own colors (38;2;r;g;b).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/theme/hex.hpp>

namespace vtr::theme {

// The place of the color nearest in Oklab, the first of equals; 0 for an empty table.
[[nodiscard]] constexpr int nearest(hex value, std::span<const hex> table) noexcept {
  const auto wanted = value.as<color::oklab>();
  int best = 0;
  double least = 4;
  for (std::size_t i = 0; i < table.size(); ++i)
    if (const double now = color::delta_e_ok(wanted, table[i].as<color::oklab>()); now < least)
      least = now, best = static_cast<int>(i);
  return best;
}

// What xterm shows for its first 16 colors unless told otherwise: 0 to 7 are SGR 30 to 37,
// and 8 to 15 are SGR 90 to 97.
inline constexpr std::array<hex, 16> xterm16{
    0x000000, 0xcd0000, 0x00cd00, 0xcdcd00, 0x0000ee, 0xcd00cd, 0x00cdcd, 0xe5e5e5,
    0x7f7f7f, 0xff0000, 0x00ff00, 0xffff00, 0x5c5cff, 0xff00ff, 0x00ffff, 0xffffff};

namespace detail {
// Colors 16 to 255: a cube of six levels a channel, then 24 greys (xterm's 256colres.h).
inline constexpr std::array<hex, 240> fixed_colors = [] {
  std::array<hex, 240> out{};
  constexpr std::uint32_t level[6] = {0, 95, 135, 175, 215, 255};
  std::size_t at = 0;
  for (const std::uint32_t red : level)
    for (const std::uint32_t green : level)
      for (const std::uint32_t blue : level)
        out[at++] = red << 16 | green << 8 | blue;
  constexpr std::uint32_t greys = 24, darkest = 8, step = 10;
  for (std::uint32_t i = 0; i < greys; ++i)
    out[at++] = (darkest + step * i) * 0x010101;
  return out;
}();
} // namespace detail

// The number, 16 to 255, of the nearest color of the 256 that is the same on every terminal.
[[nodiscard]] constexpr int terminal256(hex value) noexcept {
  constexpr int chosen_by_the_user = 16;
  return chosen_by_the_user + nearest(value, detail::fixed_colors);
}

} // namespace vtr::theme
