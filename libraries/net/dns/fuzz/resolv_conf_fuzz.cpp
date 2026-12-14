// Fuzzes the resolver configuration parser on arbitrary text: it returns at most the
// span's size, and parsing the same text into a larger span gives the same first servers.
#include <array>
#include <cstdint>
#include <string_view>
#include <vtr/dns/resolv_conf.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  std::array<vtr::io::ipv4_address, 3> few{};
  std::array<vtr::io::ipv4_address, 16> many{};
  const std::size_t n = vtr::dns::parse_resolv_conf(text, few);
  const std::size_t m = vtr::dns::parse_resolv_conf(text, many);
  if (n > few.size() || m < n)
    __builtin_trap();
  for (std::size_t i = 0; i < n; ++i)
    if (few[i] != many[i])
      __builtin_trap();
  return 0;
}
