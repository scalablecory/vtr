// Accept parsing and media-type comparison (negotiate.hpp).
#include <algorithm>
#include <cstddef>
#include <vtr/web/negotiate.hpp>

namespace vtr::web {
namespace {

constexpr bool is_ows(char c) noexcept { return c == ' ' || c == '\t'; }

std::string_view trim(std::string_view s) noexcept {
  while (!s.empty() && is_ows(s.front()))
    s.remove_prefix(1);
  while (!s.empty() && is_ows(s.back()))
    s.remove_suffix(1);
  return s;
}

char lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

// Which bytes are tchar (RFC 9110 5.6.2), a bit each: one load and a shift a byte.
constexpr struct tchar_bits {
  std::uint64_t bits[4]{};
  constexpr tchar_bits() noexcept {
    for (int c = 0; c < 256; ++c) {
      const char ch = static_cast<char>(c);
      if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
          std::string_view("!#$%&'*+-.^_`|~").find(ch) != std::string_view::npos)
        bits[c / 64] |= std::uint64_t{1} << (c % 64);
    }
  }
} tchars;

bool is_token(std::string_view s) noexcept {
  if (s.empty())
    return false;
  for (const char c : s) {
    const auto byte = static_cast<unsigned char>(c);
    if (((tchars.bits[byte / 64] >> (byte % 64)) & 1) == 0)
      return false;
  }
  return true;
}

// The position of the first `sep` in `s` outside a quoted-string (RFC 9110 5.6.4), or
// s.size().
std::size_t find_unquoted(std::string_view s, char sep) noexcept {
  bool quoted = false;
  for (std::size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (quoted) {
      if (c == '\\')
        ++i; // the quoted-pair's second octet
      else if (c == '"')
        quoted = false;
    } else if (c == '"') {
      quoted = true;
    } else if (c == sep) {
      return i;
    }
  }
  return s.size();
}

// A qvalue (RFC 9110 12.4.2) in thousandths, or -1 when it does not parse.
int parse_qvalue(std::string_view v) noexcept {
  if (v.empty() || (v[0] != '0' && v[0] != '1'))
    return -1;
  const bool one = v[0] == '1';
  if (v.size() == 1)
    return one ? 1000 : 0;
  if (v[1] != '.' || v.size() > 5)
    return -1;
  int value = 0, scale = 100;
  for (std::size_t i = 2; i < v.size(); ++i, scale /= 10) {
    const char c = v[i];
    if (c < '0' || c > '9' || (one && c != '0'))
      return -1;
    value += (c - '0') * scale;
  }
  return one ? 1000 : value;
}

// One element of an Accept list: its media range and weight, or `parsed` false when it
// does not parse or carries a parameter before its weight (then it matches no type).
struct media_range {
  bool parsed = false;
  std::string_view type, subtype;
  weight value = 0;
};

media_range parse_range(std::string_view element) noexcept {
  const std::size_t semi = find_unquoted(element, ';');
  const std::string_view range = trim(element.substr(0, semi));
  const std::size_t slash = range.find('/');
  if (slash == std::string_view::npos)
    return {};
  const std::string_view rtype = range.substr(0, slash), rsub = range.substr(slash + 1);
  if (!is_token(rtype) || !is_token(rsub) || (rtype == "*" && rsub != "*"))
    return {};
  int qvalue = 1000;
  std::string_view params = semi < element.size() ? element.substr(semi + 1) : std::string_view{};
  while (!params.empty()) {
    const std::size_t next = find_unquoted(params, ';');
    const std::string_view param = trim(params.substr(0, next));
    params = next < params.size() ? params.substr(next + 1) : std::string_view{};
    if (param.empty())
      continue;
    const std::size_t eq = param.find('=');
    const std::string_view name = param.substr(0, eq);
    if (name.size() == 1 && lower(name[0]) == 'q') {
      qvalue = eq == std::string_view::npos ? -1 : parse_qvalue(param.substr(eq + 1));
      if (qvalue < 0)
        return {};
      break; // what follows the weight is accept-ext, ignored
    }
    return {}; // a media-type parameter: the range matches no parameterless type
  }
  return {true, rtype, rsub, static_cast<weight>(qvalue)};
}

// How a parsed range rates `type`: {0, 0} when it does not match.
accept_match rate(const media_range& range, std::string_view type) noexcept {
  const std::size_t tslash = type.find('/');
  const std::string_view ttype = type.substr(0, tslash);
  const std::string_view tsub =
      tslash == std::string_view::npos ? std::string_view{} : type.substr(tslash + 1);
  std::uint8_t specificity = 0;
  if (range.type == "*")
    specificity = 1;
  else if (!equal_without_case(range.type, ttype))
    return {};
  else if (range.subtype == "*")
    specificity = 2;
  else if (equal_without_case(range.subtype, tsub))
    specificity = 3;
  else
    return {};
  return {specificity, range.value};
}

} // namespace

bool equal_without_case(std::string_view first, std::string_view second) noexcept {
  if (first.size() != second.size())
    return false;
  for (std::size_t i = 0; i < first.size(); ++i)
    if (lower(first[i]) != lower(second[i]))
      return false;
  return true;
}

void match_accepts(std::string_view accept, std::span<const std::string_view> types,
                   std::span<accept_match> out) noexcept {
  const std::size_t count = std::min(types.size(), out.size());
  while (!accept.empty()) {
    const std::size_t comma = find_unquoted(accept, ',');
    const media_range range = parse_range(accept.substr(0, comma));
    if (range.parsed)
      for (std::size_t k = 0; k < count; ++k)
        if (const accept_match m = rate(range, types[k]); m.specificity > out[k].specificity)
          out[k] = m; // the first among equals stays
    accept = comma < accept.size() ? accept.substr(comma + 1) : std::string_view{};
  }
}

accept_match match_accept(std::string_view accept, std::string_view type) noexcept {
  accept_match best{};
  match_accepts(accept, {&type, 1}, {&best, 1});
  return best;
}

std::string_view media_type_of(std::string_view content_type) noexcept {
  return trim(content_type.substr(0, content_type.find(';')));
}

} // namespace vtr::web
