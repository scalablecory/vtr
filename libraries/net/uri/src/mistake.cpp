// parse()'s walk again, for the place where it stops (RFC 3986 Appendix A and B). It asks
// parse_authority and is_ipv6 what they take, and looks for the leftmost fault; uri_fuzz
// checks that it finds one exactly when parse() refuses.
#include <algorithm>
#include <vtr/uri/detail/chars.hpp>
#include <vtr/uri/mistake.hpp>
#include <vtr/uri/uri.hpp>

namespace vtr::uri {

namespace {
using detail::in;

// The first byte of text[from, to) that is neither in `classes` nor of a whole escape.
std::optional<mistake> bad_char(std::string_view text, std::size_t from, std::size_t to,
                                std::uint8_t classes) noexcept {
  for (std::size_t i = from; i < to; ++i) {
    if (in(text[i], classes))
      continue;
    if (text[i] != '%')
      return mistake{fault::character, i};
    if (to - i < 3 || !in(text[i + 1], detail::hex) || !in(text[i + 2], detail::hex))
      return mistake{fault::escape, i};
    i += 2;
  }
  return std::nullopt;
}

// What is wrong with the authority text[from, to).
std::optional<mistake> bad_authority(std::string_view text, std::size_t from,
                                     std::size_t to) noexcept {
  const std::string_view whole = text.substr(0, to);
  if (const std::size_t at = whole.find('@', from); at != std::string_view::npos) {
    if (const auto wrong = bad_char(text, from, at,
                                    detail::unreserved | detail::sub_delim | detail::colon_at))
      return wrong;
    from = at + 1;
  }
  std::size_t host_end = std::min(whole.find(':', from), to);
  if (from < to && text[from] == '[') {
    const std::size_t close = whole.find(']', from);
    if (close == std::string_view::npos ||
        !parse_authority(text.substr(from, close + 1 - from)).has_value())
      return mistake{fault::ip, from};
    host_end = close + 1;
    if (host_end < to && text[host_end] != ':')
      return mistake{fault::character, host_end};
  } else if (const auto wrong =
                 bad_char(text, from, host_end, detail::unreserved | detail::sub_delim)) {
    return wrong;
  }
  for (std::size_t i = host_end + 1; i < to; ++i)
    if (text[i] < '0' || text[i] > '9')
      return mistake{fault::port, i};
  return std::nullopt;
}
} // namespace

std::optional<mistake> find_mistake(std::string_view text) noexcept {
  std::size_t at = 0;
  const std::size_t delim = text.find_first_of(":/?#");
  if (delim != std::string_view::npos && text[delim] == ':') {
    if (delim == 0 || !in(text[0], detail::alpha))
      return mistake{fault::scheme, 0};
    for (std::size_t i = 1; i < delim; ++i)
      if (!in(text[i], detail::scheme_char))
        return mistake{fault::scheme, i};
    at = delim + 1;
  }
  if (text.substr(at).starts_with("//")) {
    const std::size_t end = std::min(text.find_first_of("/?#", at + 2), text.size());
    if (const auto wrong = bad_authority(text, at + 2, end))
      return wrong;
    at = end;
  }
  constexpr std::uint8_t classes = detail::unreserved | detail::sub_delim | detail::colon_at |
                                   detail::slash_question;
  // Path and query have one set of characters here, '?' between them included; the fragment's
  // is the same, so only a second '#' is wrong in it.
  const std::size_t hash = std::min(text.find('#', at), text.size());
  if (const auto wrong = bad_char(text, at, hash, classes))
    return wrong;
  return bad_char(text, std::min(hash + 1, text.size()), text.size(), classes);
}

const char* describe(fault what) noexcept {
  switch (what) {
  case fault::character:
    return "a character that no address has there";
  case fault::escape:
    return "a % without two hex digits behind it";
  case fault::scheme:
    return "a : behind what is no scheme";
  case fault::ip:
    return "brackets without an IPv6 address in them";
  case fault::port:
    return "a port that is no number";
  }
  return "unknown";
}

} // namespace vtr::uri
