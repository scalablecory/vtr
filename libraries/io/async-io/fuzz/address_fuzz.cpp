// Fuzzes the IPv4 and IPv6 text parsers (addresses from configuration, names and URLs):
// whatever parses must format within its bound and parse back to the same address.
#include <cstdint>
#include <string_view>
#include <vtr/io/address.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view s(reinterpret_cast<const char*>(data), size);
  if (const auto a = vtr::io::parse_ipv6(s)) {
    char buf[46];
    const std::size_t n = format(*a, buf);
    if (n > 45 || vtr::io::parse_ipv6(std::string_view(buf, n)) != a)
      __builtin_trap();
  }
  if (const auto a = vtr::io::parse_ipv4(s)) {
    char buf[16];
    const std::size_t n = format(*a, buf);
    if (n > 15 || std::string_view(buf, n) != s) // the canonical text is the only one
      __builtin_trap();
  }
  return 0;
}
