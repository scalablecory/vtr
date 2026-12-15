// A program that converts only integers: a "key=value" line's number read with range
// checking, then written back zero-padded. It links none of charconv's double code (no
// `to_double`, `format_double`, `format_fixed` or decimal), which
// `charconv_integer_only_footprint` checks on the binary.
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vtr/charconv/integer.hpp>

namespace cc = vtr::charconv;

int main() {
  constexpr std::string_view line = "port=8080";
  const std::string_view text = line.substr(line.find('=') + 1);
  const auto port = cc::to_integer<std::uint16_t>(text);
  if (!port.has_value()) {
    std::printf("bad port: %s\n", cc::describe(port.error()));
    return 1;
  }
  if (cc::to_integer<std::uint16_t>("70000").error() != cc::error::out_of_range)
    return 1;
  char out[cc::max_integer_chars<std::uint16_t> + 1];
  const std::size_t n = cc::format_integer(*port, out, 6);
  std::printf("%.*s\n", static_cast<int>(n), out); // 008080
  return std::string_view(out, n) == "008080" ? 0 : 1;
}
