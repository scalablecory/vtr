// Internal to http2 (not part of its interface): the field checks (RFC 9113 8.2) the
// connection applies both to the field sections it receives (src/connection_headers.cpp)
// and to those it sends (src/connection_send.cpp). Mirrored in
// `libraries/net/http3/include/vtr/http3/detail/fields.hpp` (RFC 9114 4.2 and 4.3.1 have
// the same rules): change both.
#pragma once

#include <cstddef>
#include <string_view>
#include <vtr/http/parser.hpp>

namespace vtr::http2::detail {

constexpr bool upper(char c) noexcept { return c >= 'A' && c <= 'Z'; }

// RFC 9113 8.2.1: a regular field name is a token (RFC 9110 5.1) without uppercase.
inline bool valid_name(std::string_view n) noexcept {
  if (n.empty())
    return false;
  for (char c : n)
    if (!http::is_tchar(c) || upper(c))
      return false;
  return true;
}

// RFC 9113 8.2.1: no NUL, CR or LF; no leading or trailing SP or HTAB.
inline bool valid_value(std::string_view v) noexcept {
  for (char c : v)
    if (c == '\0' || c == '\r' || c == '\n')
      return false;
  if (!v.empty() && (v.front() == ' ' || v.front() == '\t' || v.back() == ' ' || v.back() == '\t'))
    return false;
  return true;
}

inline bool token(std::string_view v) noexcept {
  if (v.empty())
    return false;
  for (char c : v)
    if (!http::is_tchar(c))
      return false;
  return true;
}

constexpr bool alpha(char c) noexcept { return upper(c) || (c >= 'a' && c <= 'z'); }
constexpr bool digit(char c) noexcept { return c >= '0' && c <= '9'; }
constexpr bool hex(char c) noexcept {
  return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// RFC 9113 8.3.1: a :scheme is RFC 3986 3.1's scheme:
// ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ).
inline bool scheme_syntax(std::string_view v) noexcept {
  if (v.empty() || !alpha(v.front()))
    return false;
  for (char c : v)
    if (!alpha(c) && !digit(c) && c != '+' && c != '-' && c != '.')
      return false;
  return true;
}

// RFC 9113 8.3.1: an :authority is RFC 3986 3.2's authority: unreserved, percent-encoded
// octets, sub-delims, ":", "@", "[" and "]" (an IP literal) only; each "%" followed by two
// hex digits (which the loop then passes as digits and letters).
inline bool authority_syntax(std::string_view v) noexcept {
  constexpr std::string_view other = "-._~!$&'()*+,;=:@[]";
  for (std::size_t i = 0; i < v.size(); ++i) {
    const char c = v[i];
    if (c == '%') {
      if (i + 2 >= v.size() || !hex(v[i + 1]) || !hex(v[i + 2]))
        return false;
    } else if (!alpha(c) && !digit(c) && other.find(c) == std::string_view::npos) {
      return false;
    }
  }
  return true;
}

// RFC 9113 8.2.2: fields that are connection-specific in HTTP/1.1.
inline bool connection_specific(std::string_view n) noexcept {
  return n == "connection" || n == "proxy-connection" || n == "keep-alive" ||
         n == "transfer-encoding" || n == "upgrade";
}

// `n` is `lower` (lowercase) in any case: a token such as TE's "trailers" (RFC 9110
// 10.1.4).
inline bool equal_any_case(std::string_view n, std::string_view lower) noexcept {
  if (n.size() != lower.size())
    return false;
  for (std::size_t i = 0; i < n.size(); ++i)
    if ((upper(n[i]) ? static_cast<char>(n[i] - 'A' + 'a') : n[i]) != lower[i])
      return false;
  return true;
}

} // namespace vtr::http2::detail
