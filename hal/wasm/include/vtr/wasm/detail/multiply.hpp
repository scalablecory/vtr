// The low 128 bits of a 128-bit product, from 64-bit ones: WebAssembly has no wider
// multiplication, and the compiler calls __multi3 for it (src/runtime.cpp).
#pragma once

#include <cstdint>

namespace vtr::wasm::detail {

// A 128-bit number.
struct two_words {
  std::uint64_t low, high;
};

constexpr two_words multiply(two_words a, two_words b) noexcept {
  constexpr std::uint64_t half = 0xffffffff;
  const std::uint64_t a0 = a.low & half, a1 = a.low >> 32, b0 = b.low & half, b1 = b.low >> 32;
  const std::uint64_t p00 = a0 * b0, p01 = a0 * b1 + (p00 >> 32), p10 = a1 * b0 + (p01 & half);
  return {(p10 << 32) | (p00 & half),
          a1 * b1 + (p01 >> 32) + (p10 >> 32) + a.low * b.high + a.high * b.low};
}

} // namespace vtr::wasm::detail
