// Byte scans of the head parser, each in a portable and (on x86-64) an SSE2 version. The
// parser uses the SSE2 version when the target has SSE2 (all x86-64) unless
// VTR_HTTP_NO_SIMD is defined; both are always compiled where possible so the
// differential fuzz target (fuzz/scan_fuzz.cpp) and the tests can compare them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#if defined(__SSE2__)
#include <emmintrin.h>
#define VTR_HTTP_HAVE_SSE2 1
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
#endif

// --- what the parser uses -----------------------------------------------------------------
#if VTR_HTTP_HAVE_SSE2 && !defined(VTR_HTTP_NO_SIMD)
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
inline std::size_t invalid_target_char(std::string_view s) noexcept {
  return invalid_target_char_sse2(s);
}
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
inline std::size_t invalid_target_char(std::string_view s) noexcept {
  return invalid_target_char_portable(s);
}
#endif

} // namespace vtr::http::detail
