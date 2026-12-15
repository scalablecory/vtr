// The NTP host option, `web::ntp` (options.hpp, decision 0104; decision 0108 items 8 to 12
// and amendment A1), which <vtr/web/ntp.hpp> declares for an application and each host's
// part for it includes. Its own header because its constructor checks the name and the
// settings at compile time.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

// What web::ntp may be given beside the name.
struct ntp_settings {
  std::size_t servers = 4;          // sources kept at once: 1 to ntp::max_servers
  std::uint32_t holdover_s = 86400; // the time is given this long after the last adjustment
};

// An application's request for the time from NTP (RFC 5905): the host resolves `name`
// through its resolver as a pool (as chrony's `pool` directive: up to `servers` distinct
// addresses, each its own source; the unreachable, the refused (DENY, RSTR) and the
// unselected replaced by fresh ones), polls them on one UDP socket, and disciplines
// `web::wall_clock`, which a handler takes by reference and the router sends as Date. It
// never sets a system clock. Every host serves it.
struct ntp {
  static constexpr std::size_t max_servers = 8; // the client's associations

  // `pool_name`: a host name, 1 to 253 bytes of letters, digits, '-' and '.'; a literal (it
  // must outlive the host). Anything else, or `servers` outside 1 to max_servers or a zero
  // holdover, does not compile.
  explicit consteval ntp(const char* pool_name, ntp_settings settings = {})
      : name(pool_name), servers(settings.servers), holdover_s(settings.holdover_s) {
    std::size_t n = 0;
    for (; pool_name[n] != '\0'; ++n) {
      const char c = pool_name[n];
      const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == '-' || c == '.';
      if (!ok)
        throw "web::ntp: the name is letters, digits, '-' and '.'";
    }
    if (n == 0 || n > 253)
      throw "web::ntp: the name is 1 to 253 bytes";
    if (settings.servers == 0 || settings.servers > max_servers)
      throw "web::ntp: servers is 1 to ntp::max_servers";
    if (settings.holdover_s == 0)
      throw "web::ntp: holdover_s is not zero";
  }
  const char* name;
  std::size_t servers;
  std::uint32_t holdover_s;
  // The NTP socket, and the resolver's (one query at a time).
  static constexpr web_host::option_needs needs{.udp_sockets = 2};
};

} // namespace vtr::web
