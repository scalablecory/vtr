// qr's Reed-Solomon error correction (ISO/IEC 18004:2015 7.5.2 and Annex A): arithmetic in
// GF(2^8) modulo x^8 + x^4 + x^3 + x^2 + 1 (0x11D), the generator polynomial of degree n as
// the product of (x - a^i) for i from 0 to n - 1 with a = 2, and a block's error correction
// codewords as the remainder of its data, times x^n, divided by it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::qr::detail {

// The most error correction codewords of one block (Table 9's largest).
inline constexpr std::size_t max_block_ecc = 30;

// x * y in GF(2^8) modulo 0x11D, by Russian peasant multiplication (no tables: a fixed
// text's symbol is built in a constant expression).
constexpr std::uint8_t gf_multiply(std::uint8_t x, std::uint8_t y) noexcept {
  unsigned product = 0;
  for (int bit = 7; bit >= 0; --bit) {
    product = (product << 1) ^ ((product >> 7) * 0x11Du);
    product ^= ((static_cast<unsigned>(y) >> bit) & 1u) * x;
  }
  return static_cast<std::uint8_t>(product);
}

// The generator polynomial of `degree` (at most max_block_ecc), its coefficients from the
// highest power down, the leading 1 left out.
constexpr std::array<std::uint8_t, max_block_ecc> generator(std::size_t degree) noexcept {
  std::array<std::uint8_t, max_block_ecc> out{};
  out[degree - 1] = 1; // the polynomial 1
  std::uint8_t root = 1;
  for (std::size_t k = 0; k < degree; ++k) {
    // Multiply by (x - root): each coefficient times root, plus the next one.
    for (std::size_t j = 0; j < degree; ++j) {
      out[j] = gf_multiply(out[j], root);
      if (j + 1 < degree)
        out[j] ^= out[j + 1];
    }
    root = gf_multiply(root, 2);
  }
  return out;
}

// The `out.size()` error correction codewords of `data` under `divisor` (generator() of
// that degree).
constexpr void remainder(std::span<const std::uint8_t> data,
                         const std::array<std::uint8_t, max_block_ecc>& divisor,
                         std::span<std::uint8_t> out) noexcept {
  for (std::uint8_t& c : out)
    c = 0;
  const std::size_t degree = out.size();
  for (const std::uint8_t byte : data) {
    const auto factor = static_cast<std::uint8_t>(byte ^ out[0]);
    for (std::size_t j = 0; j + 1 < degree; ++j)
      out[j] = out[j + 1];
    out[degree - 1] = 0;
    for (std::size_t j = 0; j < degree; ++j)
      out[j] ^= gf_multiply(divisor[j], factor);
  }
}

} // namespace vtr::qr::detail
