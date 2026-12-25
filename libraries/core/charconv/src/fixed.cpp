// `fixed` (floating.hpp): `format_fixed`, and 15 digits with an exponent where that would
// be long. Both use the exact decimal, so a program that calls `fixed` links no other way
// to a number's digits.
#include <bit>
#include <cstdint>
#include <vtr/charconv/detail/decimal.hpp>
#include <vtr/charconv/detail/not_finite.hpp>
#include <vtr/charconv/floating.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::charconv::detail {
namespace {

// From here on `fixed` writes an exponent. The doubles below it, 16 apart, have at most 17
// digits before the point, and none rounds up to an 18th.
constexpr double first_long = 1e17;

// The digits that a double always has: more would show its binary fraction ("1e+300", not
// "1.0000000000000001e+300").
constexpr int long_digits = 15;

// A number from `first_long` on, up or down. Out of line: only it needs this decimal.
[[gnu::noinline]] std::size_t write_long(double value, char* out) noexcept {
  const auto bits = std::bit_cast<std::uint64_t>(value);
  constexpr std::uint64_t first_bit = std::uint64_t{1} << 52;
  decimal dec;
  dec.assign((bits & (first_bit - 1)) | first_bit);
  dec.shift(static_cast<int>(bits >> 52 & 0x7ff) - 1075);
  dec.round(long_digits); // and no zeros at the end
  char* cursor = out;
  if (value < 0)
    *cursor++ = '-';
  for (int i = 0; i < dec.nd; ++i) {
    if (i == 1)
      *cursor++ = '.';
    *cursor++ = static_cast<char>('0' + dec.digits[i]);
  }
  *cursor++ = 'e';
  *cursor++ = '+';
  const int exponent = dec.dp - 1;
  if (exponent >= 100)
    *cursor++ = static_cast<char>('0' + exponent / 100);
  *cursor++ = static_cast<char>('0' + exponent / 10 % 10);
  *cursor++ = static_cast<char>('0' + exponent % 10);
  return static_cast<std::size_t>(cursor - out);
}

} // namespace

std::size_t write_fixed(double value, int places, std::span<char, max_fixed_text> out) noexcept {
  if (places < 0 || places > max_places)
    vtr::panic("charconv::fixed: the digits after the point must be 0 to 17");
  if (value > -first_long && value < first_long)
    return format_fixed(value, places, out);
  if (!is_finite(value))
    return write_not_finite(value, out.data());
  return write_long(value, out.data());
}

} // namespace vtr::charconv::detail
