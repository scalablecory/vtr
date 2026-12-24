// The names and data the mDNS responder takes from its composition, and the checks it
// applies to them: the host label (config::hostname), a DNS-SD service type and TXT rdata
// (RFC 6763, RFC 6335). A value these refuse is refused by the responder too: it never
// sends a name cut to fit.
#pragma once

#include <cstddef>
#include <span>

namespace vtr::mdns {

// The longest config::hostname: a rename appends '-' and up to 10 digits, and the label
// must stay within 63 bytes (RFC 1035 2.3.4).
inline constexpr std::size_t max_hostname = 50;
static_assert(max_hostname + 1 + 10 <= 63);

// Whether `name` can be config::hostname: 1 to max_hostname letters, digits and hyphens, no
// hyphen first or last (RFC 952 as RFC 1123 2.1 amends it). A responder given any other has
// no name: run() returns at once and sends nothing. Only for the name this host gives
// itself: mDNS lets others use any UTF-8 (RFC 6762 16), and theirs are not checked by it.
constexpr bool valid_hostname(const char* name) noexcept {
  std::size_t n = 0;
  for (; name && name[n] != '\0'; ++n) {
    const char c = name[n];
    const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    if (n == max_hostname || !(alnum || (c == '-' && n != 0)))
      return false;
  }
  return n != 0 && name[n - 1] != '-';
}

// Whether `type` is a service type: `_name._tcp` or `_name._udp`, the name 1-15 bytes of
// letters, digits and hyphens with at least one letter, no hyphen first, last or next to
// another (RFC 6763 7, RFC 6335 5.1).
constexpr bool valid_service_type(const char* type) noexcept {
  if (type[0] != '_')
    return false;
  std::size_t n = 1;
  bool letter = false;
  while (type[n] != '\0' && type[n] != '.') {
    const char c = type[n];
    const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    letter = letter || alpha;
    if (c == '-' ? (n == 1 || type[n - 1] == '-') : !(alpha || (c >= '0' && c <= '9')))
      return false;
    ++n;
  }
  if (!letter || n > 16 || type[n] != '.' || type[n - 1] == '-') // no letter: also empty
    return false;
  const char* p = type + n + 1; // the freestanding runtimes have no strcmp
  return p[0] == '_' && ((p[1] == 't' && p[2] == 'c') || (p[1] == 'u' && p[2] == 'd')) &&
         p[3] == 'p' && p[4] == '\0';
}

// Whether `txt` is TXT rdata: length-prefixed strings that end exactly at its end
// (RFC 6763 6.1).
constexpr bool valid_txt(std::span<const std::byte> txt) noexcept {
  std::size_t at = 0;
  while (at < txt.size())
    at += 1 + std::to_integer<std::size_t>(txt[at]);
  return at == txt.size();
}

} // namespace vtr::mdns
