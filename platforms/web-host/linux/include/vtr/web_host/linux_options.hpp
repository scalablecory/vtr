// Command-line values the Linux web host's processes share (the host's main, the TLS file
// options of linux_tls.hpp, examples/web-app's Linux builds).
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vtr/charconv/integer.hpp>

namespace vtr::web::linux_host {

// A port option's value: decimal digits alone, 1 to 65535. Anything else exits the process
// (status 2) with a message naming `option` (atoi would take "abc" for 0, an ephemeral port,
// and 70000 for 4464).
inline std::uint16_t parse_port(std::string_view option, std::string_view text) {
  const auto value = charconv::to_integer<std::uint16_t>(text);
  if (text.size() > 5 || !value.has_value() || *value == 0) {
    std::fprintf(stderr, "%.*s: not a port number (1 to 65535): %.*s\n",
                 static_cast<int>(option.size()), option.data(), static_cast<int>(text.size()),
                 text.data());
    std::exit(2);
  }
  return *value;
}

// An arena page size's value (`--arena-page`, web_host::arena_pages): decimal digits alone,
// 256 to 1048576 bytes. Anything else exits the process (status 2) with a message naming
// `option`.
inline std::uint32_t parse_page_bytes(std::string_view option, std::string_view text) {
  constexpr std::uint32_t least = 256, most = 1024 * 1024;
  const auto value = charconv::to_integer<std::uint32_t>(text);
  if (text.size() > 7 || !value.has_value() || *value < least || *value > most) {
    std::fprintf(stderr, "%.*s: not a page size (256 to 1048576 bytes): %.*s\n",
                 static_cast<int>(option.size()), option.data(), static_cast<int>(text.size()),
                 text.data());
    std::exit(2);
  }
  return *value;
}

// A resolver timeout's value (`--dns-timeout-ms`, dns::config::timeout: the first round's
// wait per name server, doubled each round): decimal digits alone, 10 to 60000 ms. Under 10
// ms a loopback answer can lose to the timer; at a minute a question no server answers already
// waits three minutes per server (dns::config::attempts' two rounds). Anything else exits the
// process (status 2) with a message naming `option`.
inline std::uint32_t parse_timeout_ms(std::string_view option, std::string_view text) {
  constexpr std::uint32_t least = 10, most = 60'000;
  const auto value = charconv::to_integer<std::uint32_t>(text);
  if (text.size() > 5 || !value.has_value() || *value < least || *value > most) {
    std::fprintf(stderr, "%.*s: not a timeout (10 to 60000 ms): %.*s\n",
                 static_cast<int>(option.size()), option.data(), static_cast<int>(text.size()),
                 text.data());
    std::exit(2);
  }
  return *value;
}

// A connection count's value (`--h3-connections`, web::h3::connections: the QUIC
// endpoint's slots, each a few hundred KiB from the heap while HTTP/3 serves): decimal
// digits alone, 1 to 4096. Anything else exits the process (status 2) with a message
// naming `option`.
inline unsigned parse_connections(std::string_view option, std::string_view text) {
  constexpr unsigned least = 1, most = 4096;
  const auto value = charconv::to_integer<unsigned>(text);
  if (text.size() > 4 || !value.has_value() || *value < least || *value > most) {
    std::fprintf(stderr, "%.*s: not a connection count (1 to 4096): %.*s\n",
                 static_cast<int>(option.size()), option.data(), static_cast<int>(text.size()),
                 text.data());
    std::exit(2);
  }
  return *value;
}

} // namespace vtr::web::linux_host
