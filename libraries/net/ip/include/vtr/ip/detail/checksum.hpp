// The Internet checksum's sum (RFC 1071) three ways: two bytes at a time (the reference),
// eight at a time, and with SIMD (SSE2 on x86-64, NEON on AArch64). checksum_add uses the
// wide version: SSE2 measured no faster (ip_bench; at 64 KiB both run near cache
// bandwidth, and the compiler vectorizes the wide loop itself); NEON waits for numbers
// from an Arm core (phase 14), QEMU's emulation says nothing about its speed. All are compiled so
// the differential fuzz target (fuzz/checksum_fuzz.cpp), the tests and the benchmark compare them.
//
// The wide versions add native-order words and swap the folded result: a one's-complement
// sum is the same in either byte order up to that swap (RFC 1071 2(B)). They return a
// value congruent to the reference's, not equal to it: compare folded sums.
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/core/endian.hpp>

#if defined(__SSE2__)
#include <emmintrin.h>
#define VTR_IP_HAVE_SSE2 1
#elif defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define VTR_IP_HAVE_NEON 1
#endif

namespace vtr::ip::detail {

// Two bytes at a time as big-endian words; an odd last byte is the high byte of a word.
inline std::uint32_t checksum_add_bytewise(std::uint32_t sum,
                                           std::span<const std::byte> d) noexcept {
  std::size_t i = 0;
  for (; i + 1 < d.size(); i += 2)
    sum += load_be16(d.data() + i);
  if (i < d.size())
    sum += std::to_integer<std::uint32_t>(d[i]) << 8;
  return sum;
}

// A native-order partial sum, folded to 16 bits, as the big-endian word sum.
inline std::uint32_t native_sum_to_be(std::uint64_t acc) noexcept {
  acc = (acc & 0xffffffff) + (acc >> 32);
  acc = (acc & 0xffff) + (acc >> 16);
  acc = (acc & 0xffff) + (acc >> 16);
  acc = (acc & 0xffff) + (acc >> 16);
  auto s = static_cast<std::uint16_t>(acc);
  if constexpr (std::endian::native == std::endian::little)
    s = static_cast<std::uint16_t>((s >> 8) | (s << 8));
  return s;
}

// The native-order sum of the bytes after the last full 16-byte block, added to `acc`.
inline std::uint64_t native_tail(std::uint64_t acc, const std::byte* p, std::size_t n) noexcept {
  for (; n >= 4; p += 4, n -= 4) {
    std::uint32_t w;
    std::memcpy(&w, p, 4);
    acc += w;
  }
  if (n >= 2) {
    std::uint16_t w;
    std::memcpy(&w, p, 2);
    acc += w;
    p += 2;
    n -= 2;
  }
  if (n) { // the high byte of a big-endian word: the low byte of a little-endian one
    const auto b = std::to_integer<std::uint64_t>(*p);
    acc += std::endian::native == std::endian::little ? b : b << 8;
  }
  return acc;
}

// Eight bytes at a time, as two 32-bit halves (no carry is lost: a 64-bit accumulator of
// 33-bit additions overflows only past 2^31 words).
inline std::uint32_t checksum_add_wide(std::uint32_t sum, std::span<const std::byte> d) noexcept {
  const std::byte* p = d.data();
  std::size_t n = d.size();
  std::uint64_t a0 = 0, a1 = 0;
  for (; n >= 16; p += 16, n -= 16) {
    std::uint64_t w0, w1;
    std::memcpy(&w0, p, 8);
    std::memcpy(&w1, p + 8, 8);
    a0 += (w0 & 0xffffffff) + (w0 >> 32);
    a1 += (w1 & 0xffffffff) + (w1 >> 32);
  }
  return sum + native_sum_to_be(native_tail(a0 + a1, p, n));
}

// Copies `d` to `out` and sums it, in one pass. They may overlap: 16 bytes are read before they
// are written, going up, so only an `out` inside `d` past its start needs the copy first.
inline std::uint32_t checksum_copy_wide(std::uint32_t sum, std::byte* out,
                                        std::span<const std::byte> d) noexcept {
  const std::byte* p = d.data();
  std::size_t n = d.size();
  if (n == 0)
    return sum;
  if (std::bit_cast<std::uintptr_t>(out) - std::bit_cast<std::uintptr_t>(p) < n) {
    if (out != p)
      std::memmove(out, p, n);
    return checksum_add_wide(sum, {out, n});
  }
  std::uint64_t a0 = 0, a1 = 0;
  for (; n >= 16; p += 16, out += 16, n -= 16) {
    std::uint64_t w0, w1;
    std::memcpy(&w0, p, 8);
    std::memcpy(&w1, p + 8, 8);
    std::memcpy(out, &w0, 8);
    std::memcpy(out + 8, &w1, 8);
    a0 += (w0 & 0xffffffff) + (w0 >> 32);
    a1 += (w1 & 0xffffffff) + (w1 >> 32);
  }
  std::byte tail[16];
  if (n != 0) {
    std::memcpy(tail, p, n);
    std::memcpy(out, tail, n);
  }
  return sum + native_sum_to_be(native_tail(a0 + a1, tail, n));
}

#if VTR_IP_HAVE_SSE2
// 64 bytes at a time: 16-bit lanes widened to 32-bit accumulators. A block is at most
// 32 KiB, so a lane gains at most 2048 words of 0xffff: no overflow.
inline std::uint32_t checksum_add_sse2(std::uint32_t sum, std::span<const std::byte> d) noexcept {
  const std::byte* p = d.data();
  std::size_t n = d.size();
  const __m128i zero = _mm_setzero_si128();
  std::uint64_t acc = 0;
  while (n >= 64) {
    const std::size_t block = std::min<std::size_t>(n & ~std::size_t{63}, 32768);
    __m128i lo = zero, hi = zero;
    for (std::size_t i = 0; i < block; i += 64) {
      for (std::size_t k = 0; k < 64; k += 16) {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i + k));
        lo = _mm_add_epi32(lo, _mm_unpacklo_epi16(v, zero));
        hi = _mm_add_epi32(hi, _mm_unpackhi_epi16(v, zero));
      }
    }
    alignas(16) std::uint32_t lanes[4];
    _mm_store_si128(reinterpret_cast<__m128i*>(lanes), _mm_add_epi32(lo, hi));
    acc += std::uint64_t{lanes[0]} + lanes[1] + lanes[2] + lanes[3];
    p += block;
    n -= block;
  }
  std::uint64_t a0 = 0, a1 = 0;
  for (; n >= 16; p += 16, n -= 16) {
    std::uint64_t w0, w1;
    std::memcpy(&w0, p, 8);
    std::memcpy(&w1, p + 8, 8);
    a0 += (w0 & 0xffffffff) + (w0 >> 32);
    a1 += (w1 & 0xffffffff) + (w1 >> 32);
  }
  return sum + native_sum_to_be(native_tail(acc + a0 + a1, p, n));
}
#endif

#if VTR_IP_HAVE_NEON
// 64 bytes at a time with pairwise add-accumulate (UADALP: adjacent 16-bit lanes summed
// into 32-bit ones), into four accumulators. A block is at most 32 KiB, so a 32-bit lane
// gains at most 512 additions of 2 * 0xffff: no overflow.
inline std::uint32_t checksum_add_neon(std::uint32_t sum, std::span<const std::byte> d) noexcept {
  const auto* p = reinterpret_cast<const std::uint8_t*>(d.data());
  std::size_t n = d.size();
  std::uint64_t acc = 0;
  while (n >= 64) {
    const std::size_t block = std::min<std::size_t>(n & ~std::size_t{63}, 32768);
    uint32x4_t a0 = vdupq_n_u32(0), a1 = a0, a2 = a0, a3 = a0;
    for (std::size_t i = 0; i < block; i += 64) {
      a0 = vpadalq_u16(a0, vreinterpretq_u16_u8(vld1q_u8(p + i)));
      a1 = vpadalq_u16(a1, vreinterpretq_u16_u8(vld1q_u8(p + i + 16)));
      a2 = vpadalq_u16(a2, vreinterpretq_u16_u8(vld1q_u8(p + i + 32)));
      a3 = vpadalq_u16(a3, vreinterpretq_u16_u8(vld1q_u8(p + i + 48)));
    }
    // Widen to 64 bits before adding the four accumulators (each lane may be near 2^26).
    const uint64x2_t w = vaddq_u64(vaddq_u64(vpaddlq_u32(a0), vpaddlq_u32(a1)),
                                   vaddq_u64(vpaddlq_u32(a2), vpaddlq_u32(a3)));
    acc += vgetq_lane_u64(w, 0) + vgetq_lane_u64(w, 1);
    p += block;
    n -= block;
  }
  std::uint64_t a0 = 0, a1 = 0;
  for (; n >= 16; p += 16, n -= 16) {
    std::uint64_t w0, w1;
    std::memcpy(&w0, p, 8);
    std::memcpy(&w1, p + 8, 8);
    a0 += (w0 & 0xffffffff) + (w0 >> 32);
    a1 += (w1 & 0xffffffff) + (w1 >> 32);
  }
  return sum +
         native_sum_to_be(native_tail(acc + a0 + a1, reinterpret_cast<const std::byte*>(p), n));
}
#endif

} // namespace vtr::ip::detail
