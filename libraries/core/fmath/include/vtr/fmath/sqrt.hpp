// The square root and the classification of doubles, without the rest of fmath.
//
// sqrt is correctly rounded (round to nearest even). At run time it is the target's
// instruction where there is one; in constant evaluation, and on a target without double
// precision in hardware, it is computed from an exact integer root. A correctly rounded
// result has one value, so both agree bit for bit (IEEE 754-2019, 5.4.1).
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>

#include <vtr/wide/wide.hpp>

// How the compiler gives the instruction. Never __builtin_sqrt: it may have to set errno,
// so with -ffreestanding, or without optimization, it is a call to a libm that an image
// does not have. __ARM_FP's bit 3 is double precision in hardware.
#if __has_builtin(__builtin_elementwise_sqrt)
#if defined(__SSE2__) || defined(__wasm__)
#define VTR_FMATH_SQRT_ELEMENTWISE 1
#elif defined(__ARM_FP)
#if (__ARM_FP & 8) != 0
#define VTR_FMATH_SQRT_ELEMENTWISE 1
#endif
#elif defined(__riscv_flen)
#if __riscv_flen >= 64
#define VTR_FMATH_SQRT_ELEMENTWISE 1
#endif
#endif
#elif defined(__SSE2__)
#include <emmintrin.h>
#define VTR_FMATH_SQRT_SSE2 1
#endif

namespace vtr::fmath {

inline constexpr double nan = std::numeric_limits<double>::quiet_NaN();
inline constexpr double inf = std::numeric_limits<double>::infinity();

constexpr bool isnan(double value) noexcept { return value != value; }
constexpr bool isinf(double value) noexcept { return value == inf || value == -inf; }
constexpr bool isfinite(double value) noexcept { return !isnan(value) && !isinf(value); }
constexpr double fabs(double value) noexcept {
  return std::bit_cast<double>(std::bit_cast<std::uint64_t>(value) & ~(std::uint64_t{1} << 63));
}

namespace detail {

// Whether sqrt is the target's instruction at run time.
#if defined(VTR_FMATH_SQRT_ELEMENTWISE) || defined(VTR_FMATH_SQRT_SSE2)
inline constexpr bool sqrt_is_instruction = true;
#else
inline constexpr bool sqrt_is_instruction = false;
#endif

constexpr std::uint64_t frac_mask = (std::uint64_t{1} << 52) - 1;

// Splits finite nonzero |x| into m * 2^e with m a 53-bit integer (bit 52 set).
constexpr void decompose(double x, std::uint64_t& m, int& e) noexcept {
  const std::uint64_t b = std::bit_cast<std::uint64_t>(x);
  const int be = static_cast<int>((b >> 52) & 0x7ff);
  m = b & frac_mask;
  if (be == 0) { // subnormal
    e = -1074;
    while ((m & (std::uint64_t{1} << 52)) == 0) {
      m <<= 1;
      --e;
    }
  } else {
    m |= std::uint64_t{1} << 52;
    e = be - 1075;
  }
}

// The square root of a finite x > 0 from an exact 128-bit integer root.
constexpr double sqrt_integer(double x) noexcept {
  std::uint64_t m;
  int e;
  decompose(x, m, e);
  if (e & 1) { // make the exponent even: x = m 2^e, e even
    m <<= 1;
    e -= 1;
  }
  // M = m 2^sh with sh even and M in [2^108, 2^110): its root has 55 bits.
  int sh = 108 - (static_cast<int>(std::bit_width(m)) - 1);
  if (sh & 1)
    ++sh;
  const wide::UInt<128> big = wide::UInt<128>(m) << static_cast<std::size_t>(sh);
  const wide::UInt<128> r = wide::isqrt(big);
  const bool exact = r * r == big;
  std::uint64_t root = r.low64(); // < 2^55
  int exp2 = (e - sh) / 2;        // sqrt(x) = root * 2^exp2 (plus the remainder)
  // Round 55 bits to 53: guard bit, then sticky (bit 0 and the remainder).
  std::uint64_t q = root >> 2;
  const bool guard = (root >> 1) & 1;
  const bool sticky = (root & 1) || !exact;
  if (guard && (sticky || (q & 1)))
    ++q;
  exp2 += 2;
  if (q >> 53) { // rounding carried into a 54th bit
    q >>= 1;
    ++exp2;
  }
  // q has bit 52 set; the value is q 2^exp2, always normal for a sqrt.
  return std::bit_cast<double>((static_cast<std::uint64_t>(exp2 + 52 + 1023) << 52) |
                               (q & frac_mask));
}

} // namespace detail

// Returns a NaN and either zero as they are, and `nan` for a value below zero.
constexpr double sqrt(double value) noexcept {
  if (isnan(value))
    return value; // the instruction would quiet a signaling NaN
  if (value < 0)
    return nan; // the instruction's NaN has another sign on x86
#if defined(VTR_FMATH_SQRT_ELEMENTWISE)
  if !consteval {
    return __builtin_elementwise_sqrt(value);
  }
#elif defined(VTR_FMATH_SQRT_SSE2)
  if !consteval {
    const __m128d v = _mm_set_sd(value);
    return _mm_cvtsd_f64(_mm_sqrt_sd(v, v));
  }
#endif
  if (value == 0 || value == inf)
    return value; // keeps -0
  return detail::sqrt_integer(value);
}

} // namespace vtr::fmath
