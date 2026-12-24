// Fuzzes parse_hex_code against the grammar written another way: an optional '#', then six
// digits or three. A text it accepts is written back the same but for case, the '#' and the
// doubling; one it refuses is not in the grammar.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <vtr/color/hex.hpp>

namespace {
void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

// The six lower-case digits that `text` stands for, or nothing.
std::string spelled_out(std::string_view text) {
  if (text.starts_with('#'))
    text = text.substr(1);
  std::string digits;
  for (char each : text) {
    if (each >= 'A' && each <= 'F')
      each = static_cast<char>(each + ('a' - 'A'));
    if (std::string_view("0123456789abcdef").find(each) == std::string_view::npos)
      return {};
    digits.append(text.size() == 3 ? 2u : 1u, each);
  }
  return digits.size() == 6 && (text.size() == 3 || text.size() == 6) ? digits : std::string();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::vector<char> copy(data, data + size); // exact size: ASan sees a read past it
  const std::string_view text(copy.data(), copy.size());
  const auto code = vtr::color::parse_hex_code(text);
  const std::string wanted = spelled_out(text);
  check(code.has_value() == !wanted.empty());
  check(vtr::color::parse_hex(text).has_value() == code.has_value());
  if (code)
    check(vtr::color::to_hex(*code).view() == "#" + wanted);
  return 0;
}
