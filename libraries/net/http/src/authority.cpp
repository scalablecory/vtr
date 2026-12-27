// detail::same_authority (parser.hpp holds the contract): out of line, so http2 and http3,
// which both compare a request's Host with its :authority, link one copy.
#include <cstddef>
#include <string_view>
#include <vtr/http/parser.hpp>

namespace vtr::http::detail {

namespace {

constexpr bool upper(char c) noexcept { return c >= 'A' && c <= 'Z'; }
constexpr bool alpha(char c) noexcept { return upper(c) || (c >= 'a' && c <= 'z'); }
constexpr bool digit(char c) noexcept { return c >= '0' && c <= '9'; }
constexpr bool hex(char c) noexcept {
  return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
constexpr int hex_value(char c) noexcept { return digit(c) ? c - '0' : (c | 0x20) - 'a' + 10; }

// One octet of an authority as RFC 3986 6.2.2 normalizes it: a percent-encoded unreserved
// octet decoded (6.2.2.2), every other percent-encoded one kept as encoded (`encoded`, its
// hex digits in either case), and with `fold` a letter lowercased (6.2.2.1: the host).
struct uri_octet {
  char octet;
  bool encoded;
  friend constexpr bool operator==(uri_octet, uri_octet) = default;
};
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

// An authority's parts: the userinfo (and whether there is one, empty or not), the host,
// and the port without leading zeros, empty when it is the scheme's default.
struct parts {
  std::string_view userinfo, host, port;
  bool has_userinfo = false;
};
parts split(std::string_view v, std::string_view default_port) noexcept {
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
}

} // namespace

bool same_authority(std::string_view a, std::string_view b, std::string_view scheme) noexcept {
  const std::string_view default_port = scheme == "http" ? "80" : scheme == "https" ? "443" : "";
  const parts x = split(a, default_port), y = split(b, default_port);
  return x.has_userinfo == y.has_userinfo && same_normalized(x.userinfo, y.userinfo, false) &&
         same_normalized(x.host, y.host, true) && x.port == y.port;
}

} // namespace vtr::http::detail
