// Origins (RFC 6454 4, 5), and the parts of a reference that they are made of.
#include <vtr/uri/detail/chars.hpp>
#include <vtr/uri/normalize.hpp>
#include <vtr/uri/origin.hpp>

namespace vtr::uri {

namespace {
// The next character of a host in the form that two spellings share: a letter in lowercase,
// an escaped unreserved character as itself, any other escape as 256 and its byte, which no
// character is. `i` moves behind it.
int host_char(std::string_view host, std::size_t& i) noexcept {
  char c = host[i++];
  if (c == '%') { // parse() checked the escape
    const int byte = detail::hex_value(host[i]) * 16 + detail::hex_value(host[i + 1]);
    i += 2;
    c = static_cast<char>(byte);
    if (!detail::in(c, detail::unreserved))
      return 256 + byte;
  }
  return static_cast<unsigned char>(detail::to_lower(c));
}

bool same_host(std::string_view a, std::string_view b) noexcept {
  std::size_t i = 0;
  std::size_t j = 0;
  while (i < a.size() && j < b.size())
    if (host_char(a, i) != host_char(b, j))
      return false;
  return i == a.size() && j == b.size();
}

bool same_scheme(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (detail::to_lower(a[i]) != detail::to_lower(b[i]))
      return false;
  return true;
}
} // namespace

std::optional<std::uint16_t> usual_port(std::string_view scheme) noexcept {
  if (detail::equals_lower(scheme, "http") || detail::equals_lower(scheme, "ws"))
    return std::uint16_t{80};
  if (detail::equals_lower(scheme, "https") || detail::equals_lower(scheme, "wss"))
    return std::uint16_t{443};
  if (detail::equals_lower(scheme, "ftp"))
    return std::uint16_t{21};
  return std::nullopt;
}

std::string_view reference::host() const noexcept {
  const auto parts = has_authority ? parse_authority(authority) : std::nullopt;
  return parts ? parts->host : std::string_view();
}

std::string_view reference::userinfo() const noexcept {
  const auto parts = has_authority ? parse_authority(authority) : std::nullopt;
  return parts ? parts->userinfo : std::string_view();
}

std::optional<std::uint16_t> reference::port() const noexcept {
  const auto parts = has_authority ? parse_authority(authority) : std::nullopt;
  if (!parts)
    return std::nullopt;
  if (!parts->port.empty())
    return parts->port_number();
  return usual_port(scheme);
}

bool same_origin(std::string_view a, std::string_view b) noexcept {
  const auto one = parse(a);
  const auto other = parse(b);
  if (!one || !other || !usual_port(one->scheme) || !same_scheme(one->scheme, other->scheme))
    return false;
  const auto port = one->port();
  const std::string_view host = one->host();
  return port && port == other->port() && !host.empty() && same_host(host, other->host());
}

bool stays_on(std::string_view home, std::string_view whole) noexcept {
  const auto parts = parse(whole);
  return parts && parts->authority.find('@') == std::string_view::npos && same_origin(home, whole);
}

std::expected<std::string_view, outcome>
resolve_same_origin(std::string_view home, std::string_view link, alloc::arena& arena) noexcept {
  const auto whole = resolve(home, link, arena);
  if (!whole)
    return whole;
  if (!stays_on(home, *whole))
    return std::unexpected(outcome::malformed);
  return normalize(*whole, arena);
}

} // namespace vtr::uri
