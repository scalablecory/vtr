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

// A number option's value: decimal digits alone, no more of them than `most` has, from
// `least` to `most`. Anything else exits the process (status 2) with "OPTION: not WHAT
// (LEAST to MOSTUNIT): TEXT". One body for the parsers below.
[[gnu::noinline]] inline std::uint32_t parse_bounded(std::string_view option, std::string_view text,
                                                     std::uint32_t least, std::uint32_t most,
                                                     const char* what, const char* unit) {
  std::size_t digits = 1;
  for (std::uint32_t rest = most; rest >= 10; rest /= 10)
    ++digits;
  const auto value = charconv::to_integer<std::uint32_t>(text);
  if (text.size() > digits || !value.has_value() || *value < least || *value > most) {
    std::fprintf(stderr, "%.*s: not %s (%u to %u%s): %.*s\n", static_cast<int>(option.size()),
                 option.data(), what, static_cast<unsigned>(least), static_cast<unsigned>(most),
                 unit, static_cast<int>(text.size()), text.data());
    std::exit(2);
  }
  return *value;
}

// An arena page size's value (`--arena-page`, web_host::arena_pages): 256 to 1048576
// bytes, as parse_bounded reads it.
inline std::uint32_t parse_page_bytes(std::string_view option, std::string_view text) {
  return parse_bounded(option, text, 256, 1024 * 1024, "a page size", " bytes");
}

// A resolver timeout's value (`--dns-timeout-ms`, dns::config::timeout: the first round's
// wait per name server, twice that in each later one): 10 to 60000 ms, as parse_bounded
// reads it. Under 10 ms a loopback answer can lose to the timer; at a minute a question no
// server answers already waits five minutes per server (dns::config::attempts' three rounds).
inline std::uint32_t parse_timeout_ms(std::string_view option, std::string_view text) {
  return parse_bounded(option, text, 10, 60'000, "a timeout", " ms");
}

// A connection count's value (`--h3-connections`, web::h3::connections: the QUIC
// endpoint's slots, h3_service::slot_bytes each from the heap while HTTP/3 serves): 1 to
// 1000000, as parse_bounded reads it.
inline unsigned parse_connections(std::string_view option, std::string_view text) {
  return parse_bounded(option, text, 1, 1'000'000, "a connection count", "");
}

} // namespace vtr::web::linux_host
