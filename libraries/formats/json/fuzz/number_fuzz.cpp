// Fuzzes the number conversions two ways:
// - the input as a number's text: `to_double` agrees with glibc's strtod (correctly
//   rounded) on every text RFC 8259 6's grammar accepts and refuses every other text, and
//   `to_integer` with strtoll / strtoull where it succeeds;
// - the first eight bytes as a double's bits: `format_double` writes what std::to_chars
//   writes, within `max_double_chars`, and `to_double` reads it back to the same bits.
// Nothing here throws: the conversions return values.
#include <bit>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/json/number.hpp>

using namespace vtr::json;

namespace {

void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

void check_text(std::string_view text) {
  const auto extent = vtr::json::detail::scan_number(text);
  const bool valid = !text.empty() && extent.end == text.size();
  const auto d = to_double(text);
  if (!valid) {
    check(!d.has_value() && d.error() == error::invalid_number);
    check(to_integer<std::int64_t>(text).error() == error::invalid_number);
    return;
  }
  const std::string copy(text);
  const double reference = std::strtod(copy.c_str(), nullptr);
  if (d.has_value())
    check(std::bit_cast<std::uint64_t>(*d) == std::bit_cast<std::uint64_t>(reference));
  else
    check(d.error() == error::out_of_range && reference - reference != 0);
  const auto i = to_integer<std::int64_t>(text);
  if (i.has_value()) {
    errno = 0;
    check(std::strtoll(copy.c_str(), nullptr, 10) == *i && errno == 0);
  }
  const auto u = to_integer<std::uint64_t>(text);
  if (u.has_value() && text[0] != '-') {
    errno = 0;
    check(std::strtoull(copy.c_str(), nullptr, 10) == *u && errno == 0);
  }
}

void check_double(double v) {
  if (v - v != 0) // NaN or infinity: format_double's precondition
    return;
  std::vector<char> out(max_double_chars); // exact size: ASan sees a write past it
  const std::size_t n =
      format_double(v, std::span<char, max_double_chars>(out.data(), max_double_chars));
  char reference[64];
  const auto r = std::to_chars(reference, reference + sizeof reference, v);
  check(std::string_view(out.data(), n) == std::string_view(reference, r.ptr));
  const auto back = to_double(std::string_view(out.data(), n));
  check(back.has_value() && std::bit_cast<std::uint64_t>(*back) == std::bit_cast<std::uint64_t>(v));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::vector<char> text(data, data + size);
  check_text(std::string_view(text.data(), text.size()));
  if (size >= 8) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, data, 8);
    check_double(std::bit_cast<double>(bits));
  }
  return 0;
}
