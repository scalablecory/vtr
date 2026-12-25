// Kinds of bytes for a parser's `until` (step.hpp) and for find() (kernel.hpp):
//
//   text.until(any_of<'\r', '\n'>)  // everything before the next CR or LF
//   text.until(not_digit)           // the digits
//
// Each is compared sixteen bytes at a time with SSE2 or NEON. A kind of your own is a type
// like these; `static constexpr bool vector = false;` and `test` are enough (kernel.hpp).
#pragma once

#include <vtr/parse/kernel.hpp>

namespace vtr::parse {

// The type of any_of: true for each of the characters Which.
template <char... Which>
  requires(sizeof...(Which) > 0)
struct any_of_kind {
  static constexpr bool test(unsigned char byte) noexcept {
    return ((byte == static_cast<unsigned char>(Which)) || ...);
  }
#if VTR_PARSE_SSE2
  static constexpr bool vector = true;
  static block match(block bytes) noexcept {
    block found = _mm_setzero_si128();
    ((found = _mm_or_si128(found, _mm_cmpeq_epi8(bytes, _mm_set1_epi8(Which)))), ...);
    return found;
  }
#elif VTR_PARSE_NEON
  static constexpr bool vector = true;
  static block match(block bytes) noexcept {
    block found = vdupq_n_u8(0);
    ((found = vorrq_u8(found, vceqq_u8(bytes, vdupq_n_u8(static_cast<unsigned char>(Which))))),
     ...);
    return found;
  }
#else
  static constexpr bool vector = false;
#endif
};

// The type of not_digit: true for every byte but '0' to '9'.
struct not_digit_kind {
  static constexpr bool test(unsigned char byte) noexcept { return byte < '0' || byte > '9'; }
#if VTR_PARSE_SSE2
  static constexpr bool vector = true;
  static block match(block bytes) noexcept {
    // '0' to '9' become the ten smallest signed bytes.
    const block moved = _mm_add_epi8(bytes, _mm_set1_epi8(static_cast<char>(0x80 - '0')));
    return _mm_cmpgt_epi8(moved, _mm_set1_epi8(static_cast<char>(0x80 + 9)));
  }
#elif VTR_PARSE_NEON
  static constexpr bool vector = true;
  static block match(block bytes) noexcept {
    return vcgtq_u8(vsubq_u8(bytes, vdupq_n_u8('0')), vdupq_n_u8(9));
  }
#else
  static constexpr bool vector = false;
#endif
};

template <char... Which>
inline constexpr any_of_kind<Which...> any_of{};
inline constexpr not_digit_kind not_digit{};

} // namespace vtr::parse
