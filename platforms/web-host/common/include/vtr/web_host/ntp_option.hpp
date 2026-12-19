// The NTP host option, `web::ntp` (options.hpp, decision 0104; decision 0108 items 8 to 12
// and amendment A1), which <vtr/web/ntp.hpp> declares for an application and each host's
// part for it includes. Its own header because its constructor checks the name and the
// settings at compile time.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/web_host/options.hpp>

namespace vtr::web_host {

// Why `name` is not a host name web::ntp takes, or nullptr when it is one: 1 to 253 bytes
// of labels separated by '.', each 1 to 63 letters, digits and '-', none beginning or
// ending with '-' (RFC 1035 2.3.1 and 2.3.4, RFC 1123 2.1). No trailing '.'.
[[nodiscard]] constexpr const char* pool_name_problem(const char* name) noexcept {
  std::size_t n = 0, label = 0;
  char last = '.';
  for (; name[n] != '\0'; ++n) {
    const char c = name[n];
    if (c == '.') {
      if (label == 0)
        return "web::ntp: the name has an empty label";
      if (last == '-')
        return "web::ntp: a label of the name ends with '-'";
      label = 0;
    } else {
      const bool ok =
          (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
      if (!ok)
        return "web::ntp: the name is letters, digits, '-' and '.'";
      if (c == '-' && label == 0)
        return "web::ntp: a label of the name begins with '-'";
      if (++label > 63)
        return "web::ntp: a label of the name is over 63 bytes";
    }
    last = c;
  }
  if (n == 0 || n > 253)
    return "web::ntp: the name is 1 to 253 bytes";
  if (label == 0)
    return "web::ntp: the name has an empty label";
  if (last == '-')
    return "web::ntp: a label of the name ends with '-'";
  return nullptr;
}

} // namespace vtr::web_host

namespace vtr::web {

// What web::ntp may be given beside the name.
struct ntp_settings {
  std::size_t servers = 4;          // sources kept at once: 1 to ntp::max_servers
  std::uint32_t holdover_s = 86400; // the time is given this long after the last adjustment
  const char* local = nullptr;      // optional additional hostname, one association reserved
};

// An application's request for the time from NTP (RFC 5905): the host resolves `name`
// through its resolver as a pool (as chrony's `pool` directive: up to `servers` distinct
// addresses, each its own source; the unreachable, the refused (DENY, RSTR) and the
// unselected replaced by fresh ones), polls them on one UDP socket, and disciplines
// `web::wall_clock`, which a handler takes by reference and the router sends as Date. It
// never sets a system clock. Every host serves it.
struct ntp {
  static constexpr std::size_t max_servers = 8; // the client's associations

  // `pool_name`: a host name (web_host::pool_name_problem says which); a literal (it must
  // outlive the host). Anything else, or `servers` outside 1 to max_servers or a zero
  // holdover, does not compile.
  explicit consteval ntp(const char* pool_name, ntp_settings settings = {})
      : name(pool_name), servers(settings.servers), holdover_s(settings.holdover_s),
        local(settings.local) {
    if (const char* problem = web_host::pool_name_problem(pool_name))
      throw problem;
    if (settings.servers == 0 || settings.servers > max_servers)
      throw "web::ntp: servers is 1 to ntp::max_servers";
    if (settings.holdover_s == 0)
      throw "web::ntp: holdover_s is not zero";
    if (local != nullptr) {
      if (const char* problem = web_host::pool_name_problem(local))
        throw problem;
      if (servers < 2)
        throw "web::ntp: an additional hostname needs at least two servers";
    }
  }
  const char* name;
  std::size_t servers;
  std::uint32_t holdover_s;
  const char* local;
  // The NTP socket, and the resolver's (one query at a time).
  static constexpr web_host::option_needs needs{.udp_sockets = 2};
};

} // namespace vtr::web
