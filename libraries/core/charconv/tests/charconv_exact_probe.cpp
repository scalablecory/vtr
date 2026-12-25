// The conversions behind a line protocol, for `exact_oracle.py` (exact rationals as the
// reference):
//   R <text>          -> to_double: "B <hex bits>" or "E <error number>"
//   r <text>          -> to_float, the same
//   F <hex bits>      -> format_double's text
//   X <hex bits> <n>  -> format_fixed's text with n fraction digits
//   P <n>             -> power_of_ten: "<32 hex digits> <1 when exact>"
#include <bit>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>
#include <vtr/charconv/detail/powers.hpp>
#include <vtr/charconv/floating.hpp>

int main() {
  std::ios::sync_with_stdio(false);
  // All of the input before any output: WSL's relay to a Windows program stops for good
  // when both pipes are full.
  std::vector<std::string> lines;
  for (std::string line; std::getline(std::cin, line);)
    lines.push_back(std::move(line));
  for (const std::string& line : lines) {
    if (line.size() < 2)
      continue;
    const std::string arg = line.substr(2);
    if (line[0] == 'R') {
      const auto r = vtr::charconv::to_double(arg);
      if (r.has_value())
        std::printf("B %016" PRIx64 "\n", std::bit_cast<std::uint64_t>(*r));
      else
        std::printf("E %d\n", static_cast<int>(r.error()));
    } else if (line[0] == 'F') {
      const auto bits = std::strtoull(arg.c_str(), nullptr, 16);
      char out[vtr::charconv::max_double_chars];
      const auto n = vtr::charconv::format_double(std::bit_cast<double>(bits), out);
      std::printf("%.*s\n", static_cast<int>(n), out);
    } else if (line[0] == 'X') {
      char* end = nullptr;
      const auto bits = std::strtoull(arg.c_str(), &end, 16);
      const int digits = std::atoi(end);
      std::vector<char> out(vtr::charconv::max_fixed_chars(digits));
      const auto n = vtr::charconv::format_fixed(std::bit_cast<double>(bits), digits, out);
      std::printf("%.*s\n", static_cast<int>(n), out.data());
    } else if (line[0] == 'r') {
      const auto r = vtr::charconv::to_float(arg);
      if (r.has_value())
        std::printf("B %08" PRIx32 "\n", std::bit_cast<std::uint32_t>(*r));
      else
        std::printf("E %d\n", static_cast<int>(r.error()));
    } else if (line[0] == 'P') {
      const int n = std::atoi(arg.c_str());
      const auto power = vtr::charconv::detail::power_of_ten(n);
      std::printf("%016" PRIx64 "%016" PRIx64 " %d\n", power.high, power.low,
                  vtr::charconv::detail::is_exact_power(n) ? 1 : 0);
    }
  }
}
