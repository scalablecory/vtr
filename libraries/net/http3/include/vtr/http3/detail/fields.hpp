// Internal to http3 (not part of its interface): the field checks RFC 9114 4.2 and 4.3.1
// apply to a request's field section. Mirrored in
// `libraries/net/http2/include/vtr/http2/detail/fields.hpp` (RFC 9113 8.2, the same
// rules): change both, until they move into `http`.
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/http/parser.hpp>

namespace vtr::http3::detail {

constexpr bool upper(char c) noexcept { return c >= 'A' && c <= 'Z'; }

// 4.2: a field name is a token (RFC 9110 5.1) without uppercase.
inline bool valid_name(std::string_view n) noexcept {
  if (n.empty())
    return false;
  for (char c : n)
    if (!http::is_tchar(c) || upper(c))
      return false;
  return true;
}

// 4.2 (RFC 9110 5.5): no NUL, CR or LF; no leading or trailing SP or HTAB.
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

// Visible ASCII only (a request's :path, :authority and :scheme).
inline bool visible(std::string_view v) noexcept {
  for (char c : v)
    if (c <= 0x20 || c >= 0x7f)
      return false;
  return true;
}

constexpr bool alpha(char c) noexcept { return upper(c) || (c >= 'a' && c <= 'z'); }
constexpr bool digit(char c) noexcept { return c >= '0' && c <= '9'; }
constexpr bool hex(char c) noexcept {
  return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// 4.3.1: a :scheme is RFC 3986 3.1's scheme: ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ).
inline bool scheme_syntax(std::string_view v) noexcept {
  if (v.empty() || !alpha(v.front()))
    return false;
  for (char c : v)
    if (!alpha(c) && !digit(c) && c != '+' && c != '-' && c != '.')
      return false;
  return true;
}

// 4.3.1: an :authority is RFC 3986 3.2's authority: unreserved, percent-encoded octets,
// sub-delims, ":", "@", "[" and "]" (an IP literal) only; each "%" followed by two hex
// digits (which the loop then passes as digits and letters).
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

// One octet of an authority as RFC 3986 6.2.2 normalizes it: a percent-encoded unreserved
// octet decoded (6.2.2.2), every other percent-encoded one kept as encoded (`encoded`, its
// hex digits in either case), and with `fold` a letter lowercased (6.2.2.1: the host).
struct uri_octet {
  char octet;
  bool encoded;
  friend constexpr bool operator==(uri_octet, uri_octet) = default;
};
constexpr int hex_value(char c) noexcept { return digit(c) ? c - '0' : (c | 0x20) - 'a' + 10; }
constexpr uri_octet next_octet(std::string_view v, std::size_t& at, bool fold) noexcept {
  char c = v[at++];
  bool encoded = false;
  if (c == '%' && at + 2 <= v.size() && hex(v[at]) && hex(v[at + 1])) {
    c = static_cast<char>(hex_value(v[at]) * 16 + hex_value(v[at + 1]));
    at += 2;
    encoded = !alpha(c) && !digit(c) && c != '-' && c != '.' && c != '_' && c != '~';
  }
  if (fold && !encoded && upper(c))
    c = static_cast<char>(c - 'A' + 'a');
  return {c, encoded};
}
// Whether `a` and `b` are one octet string once each is normalized (next_octet).
constexpr bool same_normalized(std::string_view a, std::string_view b, bool fold) noexcept {
  std::size_t i = 0, j = 0;
  while (i < a.size() && j < b.size())
    if (next_octet(a, i, fold) != next_octet(b, j, fold))
      return false;
  return i == a.size() && j == b.size();
}

// 4.3.1 (RFC 9113 8.3.1): whether a Host field and an :authority name one entity, compared
// after RFC 3986 6.2's normalization: the userinfo as written but for its percent-encoding,
// the host in any case, and the port without leading zeros, empty or the scheme's default
// (6.2.3: 80 for http, 443 for https) the same as none.
constexpr bool same_authority(std::string_view a, std::string_view b,
                              std::string_view scheme) noexcept {
  struct parts {
    std::string_view userinfo, host, port;
    bool has_userinfo = false;
  };
  const std::string_view default_port = scheme == "http" ? "80" : scheme == "https" ? "443" : "";
  auto split = [default_port](std::string_view v) {
    parts p;
    if (const std::size_t at = v.rfind('@'); at != std::string_view::npos) {
      p.has_userinfo = true;
      p.userinfo = v.substr(0, at);
      v.remove_prefix(at + 1);
    }
    const std::size_t colon = v.rfind(':'), bracket = v.rfind(']');
    if (colon != std::string_view::npos && (bracket == std::string_view::npos || colon > bracket)) {
      p.port = v.substr(colon + 1);
      v = v.substr(0, colon);
    }
    while (p.port.size() > 1 && p.port.front() == '0')
      p.port.remove_prefix(1);
    if (p.port == default_port)
      p.port = {};
    p.host = v;
    return p;
  };
  const parts x = split(a), y = split(b);
  return x.has_userinfo == y.has_userinfo && same_normalized(x.userinfo, y.userinfo, false) &&
         same_normalized(x.host, y.host, true) && x.port == y.port;
}

// 4.2: fields that are connection-specific in HTTP/1.1.
inline bool connection_specific(std::string_view n) noexcept {
  return n == "connection" || n == "proxy-connection" || n == "keep-alive" ||
         n == "transfer-encoding" || n == "upgrade";
}

// `n` is `lower` (lowercase) in any case.
inline bool equal_any_case(std::string_view n, std::string_view lower) noexcept {
  if (n.size() != lower.size())
    return false;
  for (std::size_t i = 0; i < n.size(); ++i)
    if ((upper(n[i]) ? static_cast<char>(n[i] - 'A' + 'a') : n[i]) != lower[i])
      return false;
  return true;
}

// connection_specific in any case (a response's names, which may be HTTP/1.1's).
inline bool connection_specific_any_case(std::string_view n) noexcept {
  return equal_any_case(n, "connection") || equal_any_case(n, "proxy-connection") ||
         equal_any_case(n, "keep-alive") || equal_any_case(n, "transfer-encoding") ||
         equal_any_case(n, "upgrade");
}

// A Content-Length value: digits only, at most 19 of them (every such text fits 64 bits).
inline bool parse_length(std::string_view v, std::uint64_t& out) noexcept {
  if (v.empty() || v.size() > 19)
    return false;
  std::uint64_t n = 0;
  for (char c : v) {
    if (c < '0' || c > '9')
      return false;
    n = n * 10 + static_cast<std::uint64_t>(c - '0');
  }
  out = n;
  return true;
}

} // namespace vtr::http3::detail
