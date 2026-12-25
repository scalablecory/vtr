// Unsigned integers to and from hexadecimal text, for the types up to 64 bits. Header-only
// and constexpr, and separate from `integer.hpp`: a program that includes neither pays for
// neither.
//
// - `hex_to_integer<T>`: a whole text of hexadecimal digits in either case; leading zeros
//   allowed, no "0x", no sign, no spaces. Exact; a value outside `T` is `out_of_range`, and
//   any other text `invalid` (which wins when both hold).
// - `format_hex`: lower case, zero-padded to a minimum number of digits on request.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <string_view>
#include <vtr/charconv/error.hpp>
#include <vtr/charconv/integer.hpp>

namespace vtr::charconv {

// The value of one hexadecimal digit, 0 to 15, or -1 for any other character.
constexpr int hex_digit(char digit) noexcept {
  if (digit >= '0' && digit <= '9')
    return digit - '0';
  if (digit >= 'a' && digit <= 'f')
    return digit - 'a' + 10;
  if (digit >= 'A' && digit <= 'F')
    return digit - 'A' + 10;
  return -1;
}

// `text` (the whole of it) as a `T`. `invalid` when it is not the grammar above;
// `out_of_range` when the value does not fit `T`.
template <integer T>
  requires std::unsigned_integral<T>
constexpr std::expected<T, error> hex_to_integer(std::string_view text) noexcept {
  if (text.empty())
    return std::unexpected(error::invalid);
  constexpr std::uint64_t max = std::numeric_limits<T>::max();
  std::uint64_t value = 0;
  bool too_large = false; // the rest is only checked for digits
  for (const char c : text) {
    const int digit = hex_digit(c);
    if (digit < 0)
      return std::unexpected(error::invalid);
    if (value > max >> 4)
      too_large = true;
    else
      value = value << 4 | static_cast<std::uint64_t>(digit);
  }
  if (too_large)
    return std::unexpected(error::out_of_range);
  return static_cast<T>(value);
}

// The longest text `format_hex` writes for a `T` without padding.
template <integer T>
  requires std::unsigned_integral<T>
inline constexpr std::size_t max_hex_chars = sizeof(T) * 2;

// Writes `value` in lower-case hexadecimal to the start of `out`, with at least `min_digits`
// digits (zeros in front): 10 with 2 is "0a". Returns the length; 0, writing nothing, when
// `out` is too small.
template <integer T>
  requires std::unsigned_integral<T>
constexpr std::size_t format_hex(T value, std::span<char> out,
                                 std::size_t min_digits = 1) noexcept {
  std::size_t count = 1;
  for (std::uint64_t rest = std::uint64_t{value} >> 4; rest != 0; rest >>= 4)
    ++count;
  const std::size_t length = count < min_digits ? min_digits : count;
  if (length > out.size())
    return 0;
  std::uint64_t rest = value;
  for (std::size_t at = length; at != 0; rest >>= 4)
    out[--at] = "0123456789abcdef"[rest & 0xf];
  return length;
}

} // namespace vtr::charconv
