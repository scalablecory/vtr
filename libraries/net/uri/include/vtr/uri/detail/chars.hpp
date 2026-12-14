// The character classes of RFC 3986's grammar (2.2, 2.3, 3.1, 3.3, 3.4), one table lookup
// per character. The table is the uri library's own: uri.hpp, percent.hpp and the sources
// test characters only through these functions.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vtr::uri::detail {

// One bit per class a byte belongs to.
enum char_class : std::uint8_t {
  unreserved = 1,     // ALPHA DIGIT - . _ ~ (2.3)
  sub_delim = 2,      // ! $ & ' ( ) * + , ; = (2.2)
  colon_at = 4,       // : @ (pchar's extras, 3.3)
  slash_question = 8, // / ? (query's and fragment's extras, 3.4)
  scheme_char = 16,   // ALPHA DIGIT + - . (3.1)
  hex = 32,           // HEXDIG
  alpha = 64,         // ALPHA
};

struct char_table {
  std::uint8_t bits[256];
  constexpr char_table() noexcept : bits{} {
    for (int c = 0; c < 256; ++c) {
      const bool upper = c >= 'A' && c <= 'Z', lower = c >= 'a' && c <= 'z';
      const bool digit = c >= '0' && c <= '9';
      std::uint8_t b = 0;
      if (upper || lower)
        b |= alpha | unreserved | scheme_char;
      if (digit)
        b |= unreserved | scheme_char | hex;
      if ((c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))
        b |= hex;
      bits[c] = b;
    }
    for (const char* p = "-._~"; *p; ++p)
      bits[static_cast<unsigned char>(*p)] |= unreserved;
    for (const char* p = "!$&'()*+,;="; *p; ++p)
      bits[static_cast<unsigned char>(*p)] |= sub_delim;
    for (const char* p = "+-."; *p; ++p)
      bits[static_cast<unsigned char>(*p)] |= scheme_char;
    bits[static_cast<unsigned char>(':')] |= colon_at;
    bits[static_cast<unsigned char>('@')] |= colon_at;
    bits[static_cast<unsigned char>('/')] |= slash_question;
    bits[static_cast<unsigned char>('?')] |= slash_question;
  }
};
inline constexpr char_table chars{};

constexpr bool in(char c, std::uint8_t classes) noexcept {
  return (chars.bits[static_cast<unsigned char>(c)] & classes) != 0;
}

// The value of a hex digit, or -1.
constexpr int hex_value(char c) noexcept {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

constexpr char to_lower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// Whether `text` is `lower` (a constant in lower case) without case: a scheme's comparison.
constexpr bool equals_lower(std::string_view text, std::string_view lower) noexcept {
  if (text.size() != lower.size())
    return false;
  for (std::size_t i = 0; i < text.size(); ++i)
    if (to_lower(text[i]) != lower[i])
      return false;
  return true;
}

} // namespace vtr::uri::detail
