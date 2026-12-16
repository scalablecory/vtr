// Byte scans of the head parser, each in a portable version and a SIMD one: SSE2 on
// x86-64, NEON (Advanced SIMD) on AArch64. The parser uses the SIMD version the target
// has unless VTR_HTTP_NO_SIMD is defined; both are always compiled where possible so the
// differential fuzz target (fuzz/scan_fuzz.cpp) and the tests can compare them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#if defined(__SSE2__)
#include <emmintrin.h>
#define VTR_HTTP_HAVE_SSE2 1
#elif defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define VTR_HTTP_HAVE_NEON 1
#endif

namespace vtr::http::detail {

inline constexpr std::size_t not_found = ~std::size_t{0};

// --- portable ---------------------------------------------------------------------------

// Position of the first CR LF CR LF starting at or after `from`, or not_found.
constexpr std::size_t find_head_end_portable(std::string_view d, std::size_t from) noexcept {
  for (std::size_t i = from; i + 3 < d.size(); ++i)
    if (d[i] == '\r' && d[i + 1] == '\n' && d[i + 2] == '\r' && d[i + 3] == '\n')
      return i;
  return not_found;
}

// Position of the first CR LF starting at or after `from`, or not_found.
constexpr std::size_t find_crlf_portable(std::string_view d, std::size_t from) noexcept {
  for (std::size_t i = from; i + 1 < d.size(); ++i)
    if (d[i] == '\r' && d[i + 1] == '\n')
      return i;
  return not_found;
}

// Position of the first byte that cannot appear in a field value (RFC 9110 5.5: SP, HTAB,
// VCHAR, obs-text), or s.size().
constexpr std::size_t invalid_value_char_portable(std::string_view s) noexcept {
  for (std::size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    if ((c < 0x20 && c != '\t') || c == 0x7f)
      return i;
  }
  return s.size();
}

// Position of the first byte that cannot appear in a request target (VCHAR only), or
// s.size().
constexpr std::size_t invalid_target_char_portable(std::string_view s) noexcept {
  for (std::size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c <= 0x20 || c >= 0x7f)
      return i;
  }
  return s.size();
}

// The LF bytes in `s`: the parser sizes a head's field entries by its line count.
constexpr std::size_t count_lf_portable(std::string_view s) noexcept {
  std::size_t n = 0;
  for (const char c : s)
    n += c == '\n';
  return n;
}

// --- SSE2 -------------------------------------------------------------------------------
#if VTR_HTTP_HAVE_SSE2
inline __m128i load16(const char* p) noexcept {
  return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
}
inline unsigned mask16(__m128i v) noexcept { return static_cast<unsigned>(_mm_movemask_epi8(v)); }

// Finds CR bytes 16 at a time and checks each for the full terminator.
inline std::size_t find_head_end_sse2(std::string_view d, std::size_t from) noexcept {
  const __m128i cr = _mm_set1_epi8('\r');
  std::size_t i = from;
  for (; i + 16 <= d.size(); i += 16) {
    unsigned m = mask16(_mm_cmpeq_epi8(load16(d.data() + i), cr));
    while (m) {
      const std::size_t p = i + static_cast<std::size_t>(__builtin_ctz(m));
      if (p + 3 >= d.size())
        return not_found;
      if (d[p + 1] == '\n' && d[p + 2] == '\r' && d[p + 3] == '\n')
        return p;
      m &= m - 1;
    }
  }
  return find_head_end_portable(d, i);
}

inline std::size_t find_crlf_sse2(std::string_view d, std::size_t from) noexcept {
  const __m128i cr = _mm_set1_epi8('\r');
  std::size_t i = from;
  for (; i + 16 <= d.size(); i += 16) {
    unsigned m = mask16(_mm_cmpeq_epi8(load16(d.data() + i), cr));
    while (m) {
      const std::size_t p = i + static_cast<std::size_t>(__builtin_ctz(m));
      if (p + 1 >= d.size())
        return not_found;
      if (d[p + 1] == '\n')
        return p;
      m &= m - 1;
    }
  }
  return find_crlf_portable(d, i);
}

inline std::size_t invalid_value_char_sse2(std::string_view s) noexcept {
  const __m128i lim = _mm_set1_epi8(0x1f), tab = _mm_set1_epi8('\t'), del = _mm_set1_epi8(0x7f);
  std::size_t i = 0;
  for (; i + 16 <= s.size(); i += 16) {
    const __m128i v = load16(s.data() + i);
    const __m128i ctl = _mm_cmpeq_epi8(_mm_min_epu8(v, lim), v); // v <= 0x1f, unsigned
    const __m128i bad =
        _mm_or_si128(_mm_andnot_si128(_mm_cmpeq_epi8(v, tab), ctl), _mm_cmpeq_epi8(v, del));
    if (const unsigned m = mask16(bad))
      return i + static_cast<std::size_t>(__builtin_ctz(m));
  }
  const std::size_t r = invalid_value_char_portable(s.substr(i));
  return i + r;
}
// The same, where the bytes up to `readable_end` (at or past the end of `s`) may be read:
// the last part block is one load with the bytes past `s` masked off, instead of a
// byte-by-byte tail. Inside a head, a value is followed by the rest of the buffer, and most
// values are shorter than 16 bytes, so the tail was most of the scan (callgrind,
// 2026-12-09). Kept out of line: inlined into the parser's field loop, Clang spilled its
// bounds and the scan took 40% more instructions.
[[gnu::noinline]] inline std::size_t invalid_value_char_sse2(std::string_view s,
                                                             const char* readable_end) noexcept {
  const __m128i lim = _mm_set1_epi8(0x1f), tab = _mm_set1_epi8('\t'), del = _mm_set1_epi8(0x7f);
  for (std::size_t i = 0; i < s.size(); i += 16) {
    if (s.size() - i < 16 && readable_end - (s.data() + i) < 16)
      return i + invalid_value_char_portable(s.substr(i));
    const __m128i v = load16(s.data() + i);
    const __m128i ctl = _mm_cmpeq_epi8(_mm_min_epu8(v, lim), v);
    const __m128i bad =
        _mm_or_si128(_mm_andnot_si128(_mm_cmpeq_epi8(v, tab), ctl), _mm_cmpeq_epi8(v, del));
    unsigned m = mask16(bad);
    if (s.size() - i < 16)
      m &= (1u << (s.size() - i)) - 1;
    if (m)
      return i + static_cast<std::size_t>(__builtin_ctz(m));
  }
  return s.size();
}

inline std::size_t invalid_target_char_sse2(std::string_view s) noexcept {
  const __m128i lo = _mm_set1_epi8(0x20), hi = _mm_set1_epi8(0x7f);
  std::size_t i = 0;
  for (; i + 16 <= s.size(); i += 16) {
    const __m128i v = load16(s.data() + i);
    const __m128i bad = _mm_or_si128(_mm_cmpeq_epi8(_mm_min_epu8(v, lo), v),  // <= 0x20
                                     _mm_cmpeq_epi8(_mm_max_epu8(v, hi), v)); // >= 0x7f
    if (const unsigned m = mask16(bad))
      return i + static_cast<std::size_t>(__builtin_ctz(m));
  }
  return i + invalid_target_char_portable(s.substr(i));
}

// Each block's compare (0xff per LF) is subtracted from per-byte counters, which are summed
// (psadbw) before any of them could pass 255.
inline std::size_t count_lf_sse2(std::string_view s) noexcept {
  const __m128i lf = _mm_set1_epi8('\n'), zero = _mm_setzero_si128();
  std::size_t i = 0, n = 0;
  while (s.size() - i >= 16) {
    const std::size_t blocks = (s.size() - i) / 16 < 255 ? (s.size() - i) / 16 : 255;
    __m128i counts = zero;
    for (std::size_t b = 0; b < blocks; ++b, i += 16)
      counts = _mm_sub_epi8(counts, _mm_cmpeq_epi8(load16(s.data() + i), lf));
    const __m128i sums = _mm_sad_epu8(counts, zero); // two 64-bit lanes
    n += static_cast<std::size_t>(_mm_cvtsi128_si64(sums)) +
         static_cast<std::size_t>(_mm_cvtsi128_si64(_mm_unpackhi_epi64(sums, sums)));
  }
  return n + count_lf_portable(s.substr(i));
}
#endif

// --- NEON -------------------------------------------------------------------------------
#if VTR_HTTP_HAVE_NEON
inline uint8x16_t load16n(const char* p) noexcept {
  return vld1q_u8(reinterpret_cast<const std::uint8_t*>(p));
}
// NEON has no movemask: narrowing each 16-bit lane by 4 bits leaves 4 bits per byte in a
// 64-bit value (all ones where the compare matched), so a byte's index is ctz / 4.
inline std::uint64_t mask64(uint8x16_t m) noexcept {
  return vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(m), 4)), 0);
}
inline std::size_t first(std::uint64_t m) noexcept {
  return static_cast<std::size_t>(__builtin_ctzll(m)) / 4;
}

inline std::size_t find_head_end_neon(std::string_view d, std::size_t from) noexcept {
  const uint8x16_t cr = vdupq_n_u8('\r');
  std::size_t i = from;
  for (; i + 16 <= d.size(); i += 16) {
    std::uint64_t m = mask64(vceqq_u8(load16n(d.data() + i), cr));
    while (m) {
      const std::size_t p = i + first(m);
      if (p + 3 >= d.size())
        return not_found;
      if (d[p + 1] == '\n' && d[p + 2] == '\r' && d[p + 3] == '\n')
        return p;
      m &= ~(std::uint64_t{0xf} << (4 * (p - i))); // this byte's 4 bits
    }
  }
  return find_head_end_portable(d, i);
}

inline std::size_t find_crlf_neon(std::string_view d, std::size_t from) noexcept {
  const uint8x16_t cr = vdupq_n_u8('\r');
  std::size_t i = from;
  for (; i + 16 <= d.size(); i += 16) {
    std::uint64_t m = mask64(vceqq_u8(load16n(d.data() + i), cr));
    while (m) {
      const std::size_t p = i + first(m);
      if (p + 1 >= d.size())
        return not_found;
      if (d[p + 1] == '\n')
        return p;
      m &= ~(std::uint64_t{0xf} << (4 * (p - i)));
    }
  }
  return find_crlf_portable(d, i);
}

inline std::size_t invalid_value_char_neon(std::string_view s) noexcept {
  const uint8x16_t sp = vdupq_n_u8(0x20), tab = vdupq_n_u8('\t'), del = vdupq_n_u8(0x7f);
  std::size_t i = 0;
  for (; i + 16 <= s.size(); i += 16) {
    const uint8x16_t v = load16n(s.data() + i);
    const uint8x16_t ctl = vbicq_u8(vcltq_u8(v, sp), vceqq_u8(v, tab)); // < 0x20, not HTAB
    if (const std::uint64_t m = mask64(vorrq_u8(ctl, vceqq_u8(v, del))))
      return i + first(m);
  }
  return i + invalid_value_char_portable(s.substr(i));
}
// As invalid_value_char_sse2's two-argument form: the last part block in one masked load.
inline std::size_t invalid_value_char_neon(std::string_view s, const char* readable_end) noexcept {
  const uint8x16_t sp = vdupq_n_u8(0x20), tab = vdupq_n_u8('\t'), del = vdupq_n_u8(0x7f);
  for (std::size_t i = 0; i < s.size(); i += 16) {
    if (s.size() - i < 16 && readable_end - (s.data() + i) < 16)
      return i + invalid_value_char_portable(s.substr(i));
    const uint8x16_t v = load16n(s.data() + i);
    const uint8x16_t ctl = vbicq_u8(vcltq_u8(v, sp), vceqq_u8(v, tab));
    std::uint64_t m = mask64(vorrq_u8(ctl, vceqq_u8(v, del)));
    if (s.size() - i < 16)
      m &= (std::uint64_t{1} << (4 * (s.size() - i))) - 1;
    if (m)
      return i + first(m);
  }
  return s.size();
}

inline std::size_t invalid_target_char_neon(std::string_view s) noexcept {
  const uint8x16_t lo = vdupq_n_u8(0x20), hi = vdupq_n_u8(0x7f);
  std::size_t i = 0;
  for (; i + 16 <= s.size(); i += 16) {
    const uint8x16_t v = load16n(s.data() + i);
    if (const std::uint64_t m = mask64(vorrq_u8(vcleq_u8(v, lo), vcgeq_u8(v, hi))))
      return i + first(m);
  }
  return i + invalid_target_char_portable(s.substr(i));
}

// As count_lf_sse2: per-byte counters (a compare is 0xff, so subtracting adds one), summed
// before any could pass 255.
inline std::size_t count_lf_neon(std::string_view s) noexcept {
  const uint8x16_t lf = vdupq_n_u8('\n');
  std::size_t i = 0, n = 0;
  while (s.size() - i >= 16) {
    const std::size_t blocks = (s.size() - i) / 16 < 255 ? (s.size() - i) / 16 : 255;
    uint8x16_t counts = vdupq_n_u8(0);
    for (std::size_t b = 0; b < blocks; ++b, i += 16)
      counts = vsubq_u8(counts, vceqq_u8(load16n(s.data() + i), lf));
    n += vaddvq_u16(vpaddlq_u8(counts));
  }
  return n + count_lf_portable(s.substr(i));
}
#endif

// --- what the parser uses -----------------------------------------------------------------
#if VTR_HTTP_HAVE_NEON && !defined(VTR_HTTP_NO_SIMD)
inline constexpr bool simd = true;
inline std::size_t find_head_end(std::string_view d, std::size_t from) noexcept {
  return find_head_end_neon(d, from);
}
inline std::size_t find_crlf(std::string_view d, std::size_t from) noexcept {
  return find_crlf_neon(d, from);
}
inline std::size_t invalid_value_char(std::string_view s) noexcept {
  return invalid_value_char_neon(s);
}
inline std::size_t invalid_value_char(std::string_view s, const char* readable_end) noexcept {
  return invalid_value_char_neon(s, readable_end);
}
inline std::size_t invalid_target_char(std::string_view s) noexcept {
  return invalid_target_char_neon(s);
}
inline std::size_t count_lf(std::string_view s) noexcept { return count_lf_neon(s); }
#elif VTR_HTTP_HAVE_SSE2 && !defined(VTR_HTTP_NO_SIMD)
inline constexpr bool simd = true;
inline std::size_t find_head_end(std::string_view d, std::size_t from) noexcept {
  return find_head_end_sse2(d, from);
}
inline std::size_t find_crlf(std::string_view d, std::size_t from) noexcept {
  return find_crlf_sse2(d, from);
}
inline std::size_t invalid_value_char(std::string_view s) noexcept {
  return invalid_value_char_sse2(s);
}
inline std::size_t invalid_value_char(std::string_view s, const char* readable_end) noexcept {
  return invalid_value_char_sse2(s, readable_end);
}
inline std::size_t invalid_target_char(std::string_view s) noexcept {
  return invalid_target_char_sse2(s);
}
inline std::size_t count_lf(std::string_view s) noexcept { return count_lf_sse2(s); }
#else
inline constexpr bool simd = false;
inline std::size_t find_head_end(std::string_view d, std::size_t from) noexcept {
  return find_head_end_portable(d, from);
}
inline std::size_t find_crlf(std::string_view d, std::size_t from) noexcept {
  return find_crlf_portable(d, from);
}
inline std::size_t invalid_value_char(std::string_view s) noexcept {
  return invalid_value_char_portable(s);
}
inline std::size_t invalid_value_char(std::string_view s, const char*) noexcept {
  return invalid_value_char_portable(s);
}
inline std::size_t invalid_target_char(std::string_view s) noexcept {
  return invalid_target_char_portable(s);
}
inline std::size_t count_lf(std::string_view s) noexcept { return count_lf_portable(s); }
#endif

} // namespace vtr::http::detail
