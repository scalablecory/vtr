// UTF-8 decoding for the text grid: one code point at a time from untrusted text, with
// every ill-formed sequence decoded as U+FFFD (Unicode 15.0 3.9, Table 3-7, the
// well-formed byte sequences). A maximal subpart of an ill-formed sequence (the longest
// prefix of a well-formed sequence, or one byte that starts none) is one U+FFFD, the
// substitution Unicode 15.0 3.9 recommends (U+FFFD Substitution of Maximal Subparts), so
// overlong forms, surrogates, values past U+10FFFF, stray continuation bytes and sequences
// cut short each become U+FFFD and decoding goes on at the next byte that could start a
// character. Header only, no allocation.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vtr::text_grid {

inline constexpr char32_t replacement_character = 0xfffd;

// A code point decoded from the front of some text, and the bytes it took (1 to 4).
struct decoded {
  char32_t code_point = 0;
  std::size_t length = 0;
  bool malformed = false; // the bytes were ill-formed: code_point is U+FFFD
};

// The code point at the front of `text`; for empty text, {0, 0, false}.
[[nodiscard]] constexpr decoded decode_utf8(std::string_view text) noexcept {
  if (text.empty())
    return {};
  const auto byte = [&](std::size_t i) { return static_cast<std::uint8_t>(text[i]); };
  const std::uint8_t lead = byte(0);
  if (lead < 0x80)
    return {lead, 1, false};
  // The sequence's length, the lead byte's payload, and the range of the second byte
  // (Table 3-7: E0, ED, F0 and F4 narrow it; every later byte is 80 to BF).
  std::size_t length = 0;
  char32_t value = 0;
  std::uint8_t low = 0x80, high = 0xbf;
  if (lead >= 0xc2 && lead <= 0xdf) {
    length = 2;
    value = lead & 0x1fu;
  } else if (lead >= 0xe0 && lead <= 0xef) {
    length = 3;
    value = lead & 0x0fu;
    if (lead == 0xe0)
      low = 0xa0; // no overlong forms
    else if (lead == 0xed)
      high = 0x9f; // no surrogates
  } else if (lead >= 0xf0 && lead <= 0xf4) {
    length = 4;
    value = lead & 0x07u;
    if (lead == 0xf0)
      low = 0x90; // no overlong forms
    else if (lead == 0xf4)
      high = 0x8f; // nothing past U+10FFFF
  } else {
    return {replacement_character, 1, true}; // 80 to C1, F5 to FF: starts nothing
  }
  for (std::size_t i = 1; i < length; ++i) {
    if (i >= text.size())
      return {replacement_character, i, true}; // cut short
    const std::uint8_t b = byte(i);
    const std::uint8_t lo = i == 1 ? low : std::uint8_t{0x80};
    const std::uint8_t hi = i == 1 ? high : std::uint8_t{0xbf};
    if (b < lo || b > hi)
      return {replacement_character, i, true}; // the maximal subpart ends before b
    value = (value << 6) | (b & 0x3fu);
  }
  return {value, length, false};
}

} // namespace vtr::text_grid
