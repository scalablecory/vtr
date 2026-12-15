// UTF-8 well-formedness (Unicode 15.0 section 3.9, Table 3-7) and encoding, shared by the
// reader (validating strings) and the writer (refusing ill-formed strings).
#pragma once

#include <cstddef>
#include <cstdint>

namespace vtr::json::detail {

// The length of the well-formed UTF-8 sequence starting at `p` (1 to 4), or 0 when the
// bytes from `p` up to `end` do not start one (a stray continuation byte, an overlong
// form, a surrogate, a code point over U+10FFFF, or a sequence cut off by `end`).
constexpr std::size_t utf8_sequence_length(const unsigned char* p,
                                           const unsigned char* end) noexcept {
  const unsigned char lead = *p;
  if (lead < 0x80)
    return 1;
  std::size_t length = 0;
  unsigned char low = 0x80; // the second byte's range, per Table 3-7
  unsigned char high = 0xbf;
  if (lead >= 0xc2 && lead <= 0xdf) {
    length = 2;
  } else if (lead >= 0xe0 && lead <= 0xef) {
    length = 3;
    if (lead == 0xe0)
      low = 0xa0; // no overlong three-byte forms
    else if (lead == 0xed)
      high = 0x9f; // no surrogates
  } else if (lead >= 0xf0 && lead <= 0xf4) {
    length = 4;
    if (lead == 0xf0)
      low = 0x90; // no overlong four-byte forms
    else if (lead == 0xf4)
      high = 0x8f; // nothing over U+10FFFF
  } else {
    return 0; // 0x80 to 0xc1 and 0xf5 to 0xff never lead
  }
  if (static_cast<std::size_t>(end - p) < length)
    return 0;
  if (p[1] < low || p[1] > high)
    return 0;
  for (std::size_t i = 2; i < length; ++i)
    if (p[i] < 0x80 || p[i] > 0xbf)
      return 0;
  return length;
}

// Writes `cp` (a scalar value: not a surrogate, at most U+10FFFF) as UTF-8 to `out`;
// returns the byte count, 1 to 4.
constexpr std::size_t encode_utf8(std::uint32_t cp, char* out) noexcept {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<char>(0xc0 | (cp >> 6));
    out[1] = static_cast<char>(0x80 | (cp & 0x3f));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = static_cast<char>(0xe0 | (cp >> 12));
    out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
    out[2] = static_cast<char>(0x80 | (cp & 0x3f));
    return 3;
  }
  out[0] = static_cast<char>(0xf0 | (cp >> 18));
  out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
  out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
  out[3] = static_cast<char>(0x80 | (cp & 0x3f));
  return 4;
}

} // namespace vtr::json::detail
