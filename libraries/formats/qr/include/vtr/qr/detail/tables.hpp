// qr's tables from ISO/IEC 18004:2015: the error correction blocks of each version and level
// (Table 9), the alignment patterns' centres (Annex E) and the count of modules that carry
// codewords (Table 1, "data modules except format and version information"). The vectors
// in tests/qr_vectors.hpp cover every (version, level) of the first two.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace vtr::qr::detail {

// Error correction codewords of each block, by level (L, M, Q, H) and version - 1 (Table 9).
inline constexpr std::array<std::array<std::uint8_t, 40>, 4> ecc_per_block{{
    {7,  10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28,
     28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    {10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
     26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},
    {13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30,
     28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    {17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28,
     30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
}};

// Error correction blocks, by level (L, M, Q, H) and version - 1 (Table 9: the two groups'
// counts added; a version's blocks differ in length by at most one data codeword).
inline constexpr std::array<std::array<std::uint8_t, 40>, 4> blocks{{
    {1, 1, 1, 1,  1,  2,  2,  2,  2,  4,  4,  4,  4,  4,  6,  6,  6,  6,  7,  8,
     8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25},
    {1,  1,  1,  2,  2,  4,  4,  4,  5,  5,  5,  8,  9,  9,  10, 10, 11, 13, 14, 16,
     17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49},
    {1,  1,  2,  2,  4,  4,  6,  6,  8,  8,  8,  10, 12, 16, 12, 17, 16, 18, 21, 20,
     23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68},
    {1,  1,  2,  4,  4,  4,  5,  6,  8,  8,  11, 11, 16, 16, 18, 16, 19, 21, 25, 25,
     25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81},
}};

// The modules of `version` that carry codewords and remainder bits: the symbol's less its
// finder patterns with separators, timing patterns, alignment patterns, format and version
// information and the dark module (Table 1's "data modules", which include the remainder).
constexpr int raw_modules(int version) noexcept {
  int count = (16 * version + 128) * version + 64;
  if (version >= 2) {
    const int aligns = version / 7 + 2;
    count -= (25 * aligns - 10) * aligns - 55;
    if (version >= 7)
      count -= 36; // two version information blocks of 18 modules
  }
  return count;
}

// The codewords of `version`, data and error correction (Table 1's total).
constexpr int raw_codewords(int version) noexcept { return raw_modules(version) / 8; }

// The alignment patterns' centre coordinates of `version` along either axis, in `out`, and
// how many (Annex E: 0 for version 1, else version / 7 + 2, from 6 to the size less 7 in
// even steps, the first step taking what the others leave).
constexpr int alignment_centres(int version, std::array<std::uint8_t, 7>& out) noexcept {
  if (version == 1)
    return 0;
  const int count = version / 7 + 2;
  const int size = 17 + 4 * version;
  // Annex E's spacing: even, the same between all but the first two; version 32's is the one
  // that rounds the other way.
  const int step = version == 32 ? 26 : (version * 4 + count * 2 + 1) / (count * 2 - 2) * 2;
  out[0] = 6;
  int pos = size - 7;
  for (int k = count - 1; k >= 1; --k, pos -= step)
    out[static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(pos);
  return count;
}

} // namespace vtr::qr::detail
