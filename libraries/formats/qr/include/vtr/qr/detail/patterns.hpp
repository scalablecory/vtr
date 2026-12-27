// qr's modules (ISO/IEC 18004:2015): the function patterns (6.3), the format and version
// information (7.9, 7.10), the codewords' placement (7.7.3), the masks (7.8.2) and the
// penalty score that chooses one (7.8.3). A symbol and the map of its function modules are
// both `qr::symbol`s; every function here works on any MaxVersion.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/qr/detail/tables.hpp>

namespace vtr::qr::detail {

// Sets the module at (x, y) of `out` and marks it in `function` (a function module), when
// it lies inside the symbol.
template <class Symbol, class Map>
constexpr void put(Symbol& out, Map& function, int x, int y, bool on) noexcept {
  if (x < 0 || y < 0 || x >= out.size() || y >= out.size())
    return;
  out.set(x, y, on);
  function.set(x, y, true);
}

// A finder pattern centred at (x, y) with its separator (6.3.3, 6.3.4): 7 x 7 rings, dark,
// light, a dark 3 x 3, inside a light ring of one module.
template <class Symbol>
constexpr void finder(Symbol& out, Symbol& function, int x, int y) noexcept {
  for (int dy = -4; dy <= 4; ++dy)
    for (int dx = -4; dx <= 4; ++dx) {
      const int ring =
          (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
      put(out, function, x + dx, y + dy, ring != 2 && ring != 4);
    }
}

// An alignment pattern centred at (x, y) (6.3.6): 5 x 5, dark, light, one dark module.
template <class Symbol>
constexpr void alignment(Symbol& out, Symbol& function, int x, int y) noexcept {
  for (int dy = -2; dy <= 2; ++dy)
    for (int dx = -2; dx <= 2; ++dx) {
      const int ring =
          (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
      put(out, function, x + dx, y + dy, ring != 1);
    }
}

// The format information's 15 bits for `level` and `mask` (7.9.1): the level's two bits
// (L 01, M 00, Q 11, H 10) and the mask's three, a BCH (15, 5) code of them, XORed with
// 101010000010010.
constexpr unsigned format_bits(unsigned level, int mask) noexcept {
  constexpr std::array<unsigned, 4> level_bits = {1, 0, 3, 2}; // L, M, Q, H
  const unsigned data = (level_bits[level] << 3) | static_cast<unsigned>(mask);
  unsigned rem = data;
  for (int k = 0; k < 10; ++k)
    rem = (rem << 1) ^ ((rem >> 9) * 0x537u); // the generator x^10+x^8+x^5+x^4+x^2+x+1
  return ((data << 10) | rem) ^ 0x5412u;
}

// The version information's 18 bits (7.10): the version's six bits and a BCH (18, 6) code.
constexpr unsigned version_bits(int version) noexcept {
  auto rem = static_cast<unsigned>(version);
  for (int k = 0; k < 12; ++k)
    rem = (rem << 1) ^ ((rem >> 11) * 0x1F25u); // x^12+x^11+x^10+x^9+x^8+x^5+x^2+1
  return (static_cast<unsigned>(version) << 12) | rem;
}

// Both copies of the format information for `level` and `mask` (7.9.1, Figure 25), bit 0
// the least significant, and the dark module at (8, size - 8) (6.3.7 note).
template <class Symbol, class Map>
constexpr void draw_format(Symbol& out, Map& function, unsigned level, int mask) noexcept {
  const unsigned bits = format_bits(level, mask);
  const int size = out.size();
  const auto bit = [bits](int k) { return ((bits >> k) & 1u) != 0; };
  for (int k = 0; k <= 5; ++k)
    put(out, function, 8, k, bit(k));
  put(out, function, 8, 7, bit(6));
  put(out, function, 8, 8, bit(7));
  put(out, function, 7, 8, bit(8));
  for (int k = 9; k < 15; ++k)
    put(out, function, 14 - k, 8, bit(k));
  for (int k = 0; k < 8; ++k)
    put(out, function, size - 1 - k, 8, bit(k));
  for (int k = 8; k < 15; ++k)
    put(out, function, 8, size - 15 + k, bit(k));
  put(out, function, 8, size - 8, true);
}

// Both version information blocks of versions 7 and up (7.10, Figure 27): 6 x 3 above the
// bottom left finder and 3 x 6 left of the top right one. A symbol type that holds no version
// past 6 has none to draw, and its encoder none of this code.
template <class Symbol>
constexpr void draw_version(Symbol& out, Symbol& function) noexcept {
  if constexpr (Symbol::max_size >= size_of(7)) {
    if (out.version() < 7)
      return;
    const unsigned bits = version_bits(out.version());
    for (int k = 0; k < 18; ++k) {
      const bool on = ((bits >> k) & 1u) != 0;
      const int across = out.size() - 11 + k % 3;
      const int along = k / 3;
      put(out, function, across, along, on);
      put(out, function, along, across, on);
    }
  } else {
    (void)out;
    (void)function;
  }
}

// Every function pattern of `out`'s version, marked in `function`, with the format area
// reserved (drawn for mask 0; draw_format draws the chosen mask's over it).
template <class Symbol>
constexpr void draw_functions(Symbol& out, Symbol& function, unsigned level) noexcept {
  const int size = out.size();
  for (int k = 0; k < size; ++k) { // the timing patterns (6.3.5)
    put(out, function, 6, k, k % 2 == 0);
    put(out, function, k, 6, k % 2 == 0);
  }
  finder(out, function, 3, 3);
  finder(out, function, size - 4, 3);
  finder(out, function, 3, size - 4);
  std::array<std::uint8_t, 7> centres{};
  const int count = alignment_centres(out.version(), centres);
  for (int j = 0; j < count; ++j)
    for (int k = 0; k < count; ++k) {
      const bool by_finder =
          (j == 0 && k == 0) || (j == 0 && k == count - 1) || (j == count - 1 && k == 0);
      if (!by_finder)
        alignment(out, function, centres[static_cast<std::size_t>(j)],
                  centres[static_cast<std::size_t>(k)]);
    }
  draw_format(out, function, level, 0);
  draw_version(out, function);
}

// The codewords' bits into the modules that are not function modules (7.7.3): two-module
// columns from the right, up then down, the vertical timing column skipped, each bit from
// the most significant; the remainder bits left light.
template <class Symbol>
constexpr void place(Symbol& out, const Symbol& function,
                     std::span<const std::uint8_t> codewords) noexcept {
  const int size = out.size();
  const std::size_t bits = codewords.size() * 8;
  std::size_t next = 0;
  for (int right = size - 1; right >= 1; right -= 2) {
    if (right == 6)
      right = 5;
    const bool upward = ((right + 1) & 2) == 0;
    for (int step = 0; step < size; ++step)
      for (int j = 0; j < 2; ++j) {
        const int x = right - j;
        const int y = upward ? size - 1 - step : step;
        if (function.dark(x, y) || next >= bits)
          continue;
        out.set(x, y, ((codewords[next / 8] >> (7 - next % 8)) & 1u) != 0);
        ++next;
      }
  }
}

// Whether mask `mask` inverts the module at column x, row y (Table 10, with i the row and
// j the column).
constexpr bool masked(int mask, int x, int y) noexcept {
  switch (mask) {
  case 0:
    return (x + y) % 2 == 0;
  case 1:
    return y % 2 == 0;
  case 2:
    return x % 3 == 0;
  case 3:
    return (x + y) % 3 == 0;
  case 4:
    return (x / 3 + y / 2) % 2 == 0;
  case 5:
    return x * y % 2 + x * y % 3 == 0;
  case 6:
    return (x * y % 2 + x * y % 3) % 2 == 0;
  default:
    return ((x + y) % 2 + x * y % 3) % 2 == 0;
  }
}

// Applies (or, applied twice, removes) mask `mask` to every module that is not a function
// module.
template <class Symbol>
constexpr void apply_mask(Symbol& out, const Symbol& function, int mask) noexcept {
  for (int y = 0; y < out.size(); ++y)
    for (int x = 0; x < out.size(); ++x)
      if (!function.dark(x, y) && masked(mask, x, y))
        out.flip(x, y);
}

} // namespace vtr::qr::detail

#include <vtr/qr/detail/penalty.hpp>
