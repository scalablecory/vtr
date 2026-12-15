// Extensible priorities (RFC 9218): the urgency and incremental parameters, parsed from a
// Priority field value or a PRIORITY_UPDATE frame, a Structured Fields Dictionary (RFC
// 8941 3.2, parsed by 4.2).
#pragma once

#include <cstdint>
#include <string_view>

namespace vtr::http2 {

struct priority {
  std::uint8_t urgency = 3; // 0 (most urgent) to 7 (RFC 9218 4.1)
  bool incremental = false; // RFC 9218 4.2
  friend constexpr bool operator==(priority, priority) = default;
};

namespace detail {

constexpr bool sf_lcalpha(char c) noexcept { return c >= 'a' && c <= 'z'; }
constexpr bool sf_digit(char c) noexcept { return c >= '0' && c <= '9'; }
constexpr bool sf_alpha(char c) noexcept { return sf_lcalpha(c) || (c >= 'A' && c <= 'Z'); }
constexpr bool sf_tchar(char c) noexcept {
  if (sf_alpha(c) || sf_digit(c))
    return true;
  for (char t : std::string_view("!#$%&'*+-.^_`|~"))
    if (c == t)
      return true;
  return false;
}

// One bare item (RFC 8941 4.2.3.1), its kind and, for integers and booleans, its value.
struct sf_item {
  enum kind_t : std::uint8_t { integer, decimal, string, token, bytes, boolean } kind{};
  std::int64_t value = 0;
};

struct sf_parser {
  std::string_view s;
  std::size_t i = 0;
  [[nodiscard]] constexpr bool end() const noexcept { return i >= s.size(); }
  [[nodiscard]] constexpr char peek() const noexcept { return i < s.size() ? s[i] : '\0'; }
  constexpr void sp() noexcept {
    while (peek() == ' ')
      ++i;
  }
  constexpr void ows() noexcept {
    while (peek() == ' ' || peek() == '\t')
      ++i;
  }
  constexpr bool key(std::string_view& k) noexcept {
    const std::size_t b = i;
    if (!sf_lcalpha(peek()) && peek() != '*')
      return false;
    ++i;
    while (sf_lcalpha(peek()) || sf_digit(peek()) || peek() == '_' || peek() == '-' ||
           peek() == '.' || peek() == '*')
      ++i;
    k = s.substr(b, i - b);
    return true;
  }
  constexpr bool bare(sf_item& it) noexcept {
    const char c = peek();
    if (c == '-' || sf_digit(c)) { // 4.2.4
      // Read a digit at a time, not through `charconv`: the grammar bounds the digits on
      // each side of the dot, and the number ends at the first byte that is neither, inside
      // a longer text.
      bool neg = false;
      if (c == '-') {
        neg = true;
        ++i;
      }
      if (!sf_digit(peek()))
        return false;
      std::int64_t v = 0;
      int digits = 0, frac = -1;
      while (sf_digit(peek()) || (peek() == '.' && frac < 0)) {
        if (peek() == '.') {
          if (digits > 12)
            return false;
          frac = 0;
          ++i;
          continue;
        }
        if (frac >= 0)
          ++frac;
        else
          ++digits;
        if (digits > 15 || frac > 3)
          return false;
        v = v * 10 + (peek() - '0');
        ++i;
      }
      if (frac == 0)
        return false; // a trailing dot
      it.kind = frac > 0 ? sf_item::decimal : sf_item::integer;
      it.value = neg ? -v : v;
      return true;
    }
    if (c == '"') { // 4.2.5
      ++i;
      for (;;) {
        if (end())
          return false;
        const char d = s[i++];
        if (d == '\\') {
          if (end() || (s[i] != '"' && s[i] != '\\'))
            return false;
          ++i;
        } else if (d == '"') {
          break;
        } else if (d < 0x20 || d > 0x7e) {
          return false;
        }
      }
      it.kind = sf_item::string;
      return true;
    }
    if (sf_alpha(c) || c == '*') { // 4.2.6
      ++i;
      while (sf_tchar(peek()) || peek() == ':' || peek() == '/')
        ++i;
      it.kind = sf_item::token;
      return true;
    }
    if (c == ':') { // 4.2.7
      ++i;
      for (;;) {
        if (end())
          return false;
        const char d = s[i++];
        if (d == ':')
          break;
        if (!(sf_alpha(d) || sf_digit(d) || d == '+' || d == '/' || d == '='))
          return false;
      }
      it.kind = sf_item::bytes;
      return true;
    }
    if (c == '?') { // 4.2.8
      ++i;
      if (peek() != '0' && peek() != '1')
        return false;
      it.kind = sf_item::boolean;
      it.value = peek() == '1';
      ++i;
      return true;
    }
    return false;
  }
  constexpr bool params() noexcept { // 4.2.3.2
    while (peek() == ';') {
      ++i;
      sp();
      std::string_view k;
      if (!key(k))
        return false;
      if (peek() == '=') {
        ++i;
        sf_item it;
        if (!bare(it))
          return false;
      }
    }
    return true;
  }
  // An item or inner list, then its parameters; `it` is set for a bare item.
  constexpr bool member(sf_item& it, bool& is_item) noexcept {
    if (peek() == '(') { // 4.2.1.2
      ++i;
      is_item = false;
      for (;;) {
        sp();
        if (peek() == ')') {
          ++i;
          return params();
        }
        sf_item x;
        if (!bare(x) || !params())
          return false;
        if (peek() != ' ' && peek() != ')')
          return false;
      }
    }
    is_item = true;
    return bare(it) && params();
  }
};

} // namespace detail

// Applies a Priority field value (or a PRIORITY_UPDATE's) over `p`: a Dictionary that
// fails to parse changes nothing; unknown keys, out-of-range values and values of the
// wrong type are ignored (RFC 9218 4). The last of duplicate keys wins (RFC 8941 4.2.2).
constexpr priority parse_priority(std::string_view v, priority p = {}) noexcept {
  detail::sf_parser ps{v};
  ps.sp();
  if (ps.end())
    return p; // an empty field: nothing to apply
  // The last value of each key, applied once the whole Dictionary has parsed.
  detail::sf_item u{}, inc{};
  bool u_seen = false, u_item = false, i_seen = false, i_item = false;
  for (;;) {
    std::string_view k;
    if (!ps.key(k))
      return p;
    detail::sf_item it{detail::sf_item::boolean, 1};
    bool is_item = true;
    if (ps.peek() == '=') {
      ++ps.i;
      if (!ps.member(it, is_item))
        return p;
    } else if (!ps.params()) {
      return p;
    }
    if (k == "u") {
      u = it;
      u_seen = true;
      u_item = is_item;
    } else if (k == "i") {
      inc = it;
      i_seen = true;
      i_item = is_item;
    }
    ps.ows();
    if (ps.end()) {
      priority out = p;
      if (u_seen && u_item && u.kind == detail::sf_item::integer && u.value >= 0 && u.value <= 7)
        out.urgency = static_cast<std::uint8_t>(u.value);
      if (i_seen && i_item && inc.kind == detail::sf_item::boolean)
        out.incremental = inc.value != 0;
      return out;
    }
    if (ps.peek() != ',')
      return p;
    ++ps.i;
    ps.ows();
    if (ps.end())
      return p; // a trailing comma
  }
}

} // namespace vtr::http2
