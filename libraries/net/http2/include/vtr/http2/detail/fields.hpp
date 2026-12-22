// Internal to http2 (not part of its interface): the field checks (RFC 9113 8.2) the
// connection applies both to the field sections it receives (src/connection_headers.cpp)
// and to those it sends (src/connection_send.cpp). Mirrored in
// `libraries/net/http3/include/vtr/http3/detail/fields.hpp` (RFC 9114 4.2 has the same
// rules): change both.
#pragma once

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

// RFC 9113 8.2.2: fields that are connection-specific in HTTP/1.1.
inline bool connection_specific(std::string_view n) noexcept {
  return n == "connection" || n == "proxy-connection" || n == "keep-alive" ||
         n == "transfer-encoding" || n == "upgrade";
}

} // namespace vtr::http2::detail
