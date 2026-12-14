// Compile-time pieces of a route: the string a template argument holds, a path pattern's
// parse, the syntax of each kind of capture, and a predicate's description. Every function
// here is constexpr: the patterns are parsed while compiling, and the syntax checks run at
// matching time on a request's raw segments too. Nothing here allocates or throws.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vtr::web {

// A string given as a template argument (`web::get<"/todos/{id}", find>`): the text
// without its terminating NUL is view().
template <std::size_t N>
struct fixed_string {
  char text[N]{};
  constexpr fixed_string() noexcept = default;
  consteval fixed_string(const char (&s)[N]) noexcept { // NOLINT(google-explicit-constructor)
    for (std::size_t i = 0; i < N; ++i)
      text[i] = s[i];
  }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {text, N - 1}; }
  [[nodiscard]] static constexpr std::size_t length() noexcept { return N - 1; }
};

namespace detail {

// The deepest pattern, in segments, and the most predicates on one route.
inline constexpr std::size_t max_segments = 16;
inline constexpr std::size_t max_predicates = 4;
// Route and node indices are 16 bits; this many routes at most in one table.
inline constexpr std::size_t max_routes = 4096;
inline constexpr std::uint16_t no_node = 0xffff;

// What one pattern segment matches. The four capture kinds between `literal` and `rest`
// are a trie node's capture branches, tried in this order after its literals; `rest` (a
// trailing `{name...}`) is tried last.
enum class seg_kind : std::uint8_t {
  literal,
  digits,        // an unsigned integer: one or more decimal digits
  signed_digits, // a signed integer: an optional '-', then one or more decimal digits
  boolean,       // "true" or "false"
  text,          // any non-empty segment (a string_view, or a type with from_text)
  rest,          // the rest of the path after its '/', possibly empty
};
inline constexpr std::size_t capture_kinds = 4; // digits, signed_digits, boolean, text

constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

constexpr bool all_digits(std::string_view s) noexcept {
  if (s.empty())
    return false;
  for (const char c : s)
    if (!is_digit(c))
      return false;
  return true;
}

// Whether a raw segment has the syntax of capture kind `k` (a capture branch). Checked on
// the segment as received: an escaped digit ("%31") is not a digit, so such a segment
// matches only a text capture.
constexpr bool syntax_ok(seg_kind k, std::string_view raw) noexcept {
  switch (k) {
  case seg_kind::digits:
    return all_digits(raw);
  case seg_kind::signed_digits:
    return all_digits(!raw.empty() && raw.front() == '-' ? raw.substr(1) : raw);
  case seg_kind::boolean:
    return raw == "true" || raw == "false";
  case seg_kind::text:
    return !raw.empty();
  default:
    return false;
  }
}

// Whether two capture kinds can both take one segment ("12" is digits, signed and text).
constexpr bool kinds_overlap(seg_kind a, seg_kind b) noexcept {
  if (a == b || a == seg_kind::text || b == seg_kind::text)
    return true;
  return (a == seg_kind::digits && b == seg_kind::signed_digits) ||
         (a == seg_kind::signed_digits && b == seg_kind::digits);
}

// RFC 9110 5.6.2 tchar.
constexpr bool is_tchar(char c) noexcept {
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c))
    return true;
  return std::string_view("!#$%&'*+-.^_`|~").find(c) != std::string_view::npos;
}

constexpr bool is_token(std::string_view s) noexcept {
  if (s.empty())
    return false;
  for (const char c : s)
    if (!is_tchar(c))
      return false;
  return true;
}

// A token with no upper-case letter (field names and media types are written in lower
// case in a table, and compared without case against a request).
constexpr bool is_lower_token(std::string_view s) noexcept {
  if (!is_token(s))
    return false;
  for (const char c : s)
    if (c >= 'A' && c <= 'Z')
      return false;
  return true;
}

// A literal segment's characters: RFC 3986 pchar without '%' (a pattern holds no escape)
// and without the braces of a capture. A request's segment matches a literal byte for
// byte, or with escapes of unreserved characters decoded; an escape of a reserved
// character never matches that character (RFC 3986 2.2, 6.2.2.2: "%3B" is not ';').
constexpr bool is_literal_char(char c) noexcept {
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c))
    return true;
  return std::string_view("-._~!$&'()*+,;=:@").find(c) != std::string_view::npos;
}

// Why a pattern does not parse (each a compile error naming the route).
enum class pattern_error : std::uint8_t {
  none,
  no_leading_slash, // a path starts with '/'
  empty_segment,    // "//" or a trailing '/' (only "/" itself ends in one)
  bad_literal,      // a character outside pchar, '%', or a "." or ".." segment
  bad_capture,      // "{" without "}", an empty name, or a name that is not [A-Za-z0-9_]
  rest_not_last,    // "{name...}" anywhere but the last segment
  too_deep,         // more than max_segments segments
  duplicate_name,   // two captures with one name
};

// One segment of a parsed pattern: a literal's text, or a capture's name. A capture's kind
// is `text` here; the route sets it from the handler's parameter type.
struct segment {
  std::string_view text;
  seg_kind kind = seg_kind::literal;
  std::uint64_t hash = 0; // of `text` (text_hash): compared before the text
};

// FNV-1a over `text`: the table's checks compare literals and methods by it first, as the
// constant evaluator counts every character a string comparison reads.
constexpr std::uint64_t text_hash(std::string_view text) noexcept {
  std::uint64_t h = 0xcbf29ce484222325u;
  for (const char c : text)
    h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3u;
  return h;
}

// Whether two texts with these hashes are equal: the hashes first.
constexpr bool same_text(std::uint64_t ha, std::string_view a, std::uint64_t hb,
                         std::string_view b) noexcept {
  return ha == hb && a == b;
}

// A path pattern, parsed: "/" has no segments.
struct pattern {
  segment segs[max_segments]{};
  std::uint8_t count = 0;
  std::uint8_t captures = 0; // capture segments, the catch-all included
  bool rest = false;         // the last segment is a catch-all
  pattern_error error = pattern_error::none;
};

constexpr bool is_name_char(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c) || c == '_';
}

// One segment's text ("todos", "{id}", "{path...}") into `out`.
constexpr pattern_error parse_segment(std::string_view s, segment& out, bool& out_rest) noexcept {
  out_rest = false;
  if (s.empty())
    return pattern_error::empty_segment;
  if (s.front() != '{') {
    if (s == "." || s == "..")
      return pattern_error::bad_literal;
    for (const char c : s)
      if (!is_literal_char(c))
        return pattern_error::bad_literal;
    out = {s, seg_kind::literal, text_hash(s)};
    return pattern_error::none;
  }
  if (s.size() < 3 || s.back() != '}')
    return pattern_error::bad_capture;
  std::string_view name = s.substr(1, s.size() - 2);
  if (name.ends_with("...")) {
    name.remove_suffix(3);
    out_rest = true;
  }
  if (name.empty())
    return pattern_error::bad_capture;
  for (const char c : name)
    if (!is_name_char(c))
      return pattern_error::bad_capture;
  out = {name, out_rest ? seg_kind::rest : seg_kind::text, text_hash(name)};
  return pattern_error::none;
}

// Parses a path pattern: "/", or one or more "/segment", each a literal, a capture
// "{name}", or (last only) a catch-all "{name...}". Errors are values, for the route's
// static_assert to name.
constexpr pattern parse_pattern(std::string_view path) noexcept {
  pattern out{};
  if (path.empty() || path.front() != '/') {
    out.error = pattern_error::no_leading_slash;
    return out;
  }
  if (path == "/")
    return out;
  while (!path.empty()) {
    path.remove_prefix(1); // the '/'
    const std::size_t end = path.find('/');
    const std::string_view text = path.substr(0, end);
    path = end == std::string_view::npos ? std::string_view{} : path.substr(end);
    if (out.rest) {
      out.error = pattern_error::rest_not_last;
      return out;
    }
    if (out.count == max_segments) {
      out.error = pattern_error::too_deep;
      return out;
    }
    segment seg{};
    bool rest = false;
    if (const pattern_error e = parse_segment(text, seg, rest); e != pattern_error::none) {
      out.error = e;
      return out;
    }
    if (seg.kind != seg_kind::literal) {
      for (std::uint8_t i = 0; i < out.count; ++i)
        if (out.segs[i].kind != seg_kind::literal && out.segs[i].text == seg.text) {
          out.error = pattern_error::duplicate_name;
          return out;
        }
      ++out.captures;
    }
    out.rest = rest;
    out.segs[out.count++] = seg;
  }
  return out;
}

// The kinds of route predicate (predicates.hpp).
enum class predicate_kind : std::uint8_t {
  header,       // a field equal to a value
  content_type, // the Content-Type's media type
  accepts,      // a media type the Accept field allows (negotiated, RFC 9110 12.5.1)
  host,         // the request's host, without its port
  query,        // a query parameter equal to a value
};

// A predicate as the table sees it: `name` is a field or parameter name (lower case for a
// field), `value` what it must be, `fail` the status of a request it refuses.
struct predicate_info {
  predicate_kind kind = predicate_kind::header;
  std::string_view name, value;
  std::uint16_t fail = 404;
};

} // namespace detail
} // namespace vtr::web
