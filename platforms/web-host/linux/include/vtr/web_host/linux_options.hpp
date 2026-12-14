// Command-line values the Linux web host's processes share (the host's main, the TLS file
// options of linux_tls.hpp, examples/web-app's Linux builds).
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace vtr::web::linux_host {

// A port option's value: decimal digits alone, 1 to 65535. Anything else exits the process
// (status 2) with a message naming `option` (atoi would take "abc" for 0, an ephemeral port,
// and 70000 for 4464).
inline std::uint16_t parse_port(std::string_view option, std::string_view text) {
  unsigned value = 0;
  bool ok = !text.empty() && text.size() <= 5;
  for (char c : text) {
    if (c < '0' || c > '9') {
      ok = false;
      break;
    }
    value = value * 10 + static_cast<unsigned>(c - '0');
  }
  if (!ok || value == 0 || value > 65535) {
    std::fprintf(stderr, "%.*s: not a port number (1 to 65535): %.*s\n",
                 static_cast<int>(option.size()), option.data(), static_cast<int>(text.size()),
                 text.data());
    std::exit(2);
  }
  return static_cast<std::uint16_t>(value);
}

} // namespace vtr::web::linux_host
