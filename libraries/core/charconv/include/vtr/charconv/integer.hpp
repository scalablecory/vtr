// Integers to and from decimal text, for every integer type up to 64 bits. Header-only
// and constexpr, so a program that converts only integers links no floating-point code
// (`floating.hpp` is separate, and its bodies are in `src/`).
//
// - `to_integer<T>`: a whole text of decimal digits, `-` first only for a signed `T`;
//   leading zeros allowed ("007" is 7), no `+`, no spaces, no other base. Exact; a value
//   outside `T` is `out_of_range`, and any other text `invalid` (which wins when both
//   hold: "99999999999999999999x" is `invalid`).
// - `format_integer`: decimal, `-` first when negative, zero-padded to a minimum number
//   of digits on request (fixed-width fields: "07" for an hour), into a buffer.
// - `digits`: the same as an object that holds its characters (text.hpp).
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/charconv/error.hpp>
#include <vtr/charconv/text.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::charconv {

// The integer types the conversions take: every standard one but `bool` and the
// character types, up to 64 bits.
template <class T>
concept integer = std::integral<T> && !std::same_as<T, bool> && !std::same_as<T, char> &&
                  !std::same_as<T, wchar_t> && !std::same_as<T, char8_t> &&
                  !std::same_as<T, char16_t> && !std::same_as<T, char32_t> && sizeof(T) <= 8;

// `text` (the whole of it) as a `T`. `invalid` when it is not the grammar above;
// `out_of_range` when the value does not fit `T`. "-0" is 0 for a signed `T`.
template <integer T>
constexpr std::expected<T, error> to_integer(std::string_view text) noexcept {
  std::size_t at = 0;
  bool negative = false;
  if constexpr (std::is_signed_v<T>) {
    if (!text.empty() && text[0] == '-') {
      negative = true;
      at = 1;
    }
  }
  if (at == text.size())
    return std::unexpected(error::invalid);
  std::uint64_t magnitude = 0;
  bool too_large = false; // past 64 bits: the rest is only checked for digits
  for (; at < text.size(); ++at) {
    const char c = text[at];
    if (c < '0' || c > '9')
      return std::unexpected(error::invalid);
    const auto digit = static_cast<std::uint64_t>(c - '0');
    if (magnitude > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
      too_large = true;
    else if (!too_large)
      magnitude = magnitude * 10 + digit;
  }
  if (too_large)
    return std::unexpected(error::out_of_range);
  if (!negative) {
    if (magnitude > static_cast<std::uint64_t>(std::numeric_limits<T>::max()))
      return std::unexpected(error::out_of_range);
    return static_cast<T>(magnitude);
  }
  if constexpr (std::is_signed_v<T>) {
    if (magnitude == 0)
      return T{0};
    // -min() as an unsigned magnitude, computed without overflowing T.
    const std::uint64_t limit =
        static_cast<std::uint64_t>(-(std::numeric_limits<T>::min() + 1)) + 1;
    if (magnitude > limit)
      return std::unexpected(error::out_of_range);
    return static_cast<T>(-static_cast<T>(magnitude - 1) - 1);
  } else {
    return std::unexpected(error::invalid); // not reached: no sign for an unsigned T
  }
}

// The longest text `format_integer` writes for a `T` without padding: every digit of its
// widest value, and a sign for a signed `T` ("-9223372036854775808" is 20).
template <integer T>
inline constexpr std::size_t max_integer_chars =
    static_cast<std::size_t>(std::numeric_limits<T>::digits10) + 1 + (std::is_signed_v<T> ? 1 : 0);

namespace detail {

// `format_integer`'s writer, for every type: `magnitude` in decimal, `-` first when
// `negative`. Never inlined, so a program holds one copy of it however many places
// format an integer: inlined, its loops add a few hundred bytes to every call site.
[[gnu::noinline]] constexpr std::size_t format_decimal(bool negative, std::uint64_t magnitude,
                                                       std::span<char> out,
                                                       std::size_t min_digits) noexcept {
  char digits[20]; // room for the largest 64-bit value, filled from the end
  std::size_t first = sizeof digits;
  do {
    digits[--first] = static_cast<char>('0' + magnitude % 10);
    magnitude /= 10;
  } while (magnitude != 0);
  const std::size_t count = sizeof digits - first;
  if (min_digits > out.size())
    return 0;
  const std::size_t width = count < min_digits ? min_digits : count;
  const std::size_t length = (negative ? 1 : 0) + width;
  if (length > out.size())
    return 0;
  std::size_t at = 0;
  if (negative)
    out[at++] = '-';
  if consteval {
    for (std::size_t i = count; i < width; ++i)
      out[at++] = '0';
    for (std::size_t i = first; i < sizeof digits; ++i)
      out[at++] = digits[i];
  } else {
    // At run time a fill and a copy: as loops, unrolled, they triple the writer's size.
    __builtin_memset(out.data() + at, '0', width - count);
    __builtin_memcpy(out.data() + at + (width - count), digits + first, count);
  }
  return length;
}

} // namespace detail

// Writes `value` in decimal to the start of `out`, `-` first when negative, with at least
// `min_digits` digits (zeros in front; the sign not counted): -7 with 3 is "-007".
// Returns the length; 0, writing nothing, when `out` is too small: look at it, or use
// `digits`.
template <integer T>
[[nodiscard]] constexpr std::size_t format_integer(T value, std::span<char> out,
                                                   std::size_t min_digits = 1) noexcept {
  bool negative = false;
  std::uint64_t magnitude = 0;
  if constexpr (std::is_signed_v<T>) {
    negative = value < 0;
    // The magnitude of min() too: negate in 64 unsigned bits.
    magnitude = negative ? 0 - static_cast<std::uint64_t>(static_cast<std::int64_t>(value))
                         : static_cast<std::uint64_t>(value);
  } else {
    magnitude = value;
  }
  return detail::format_decimal(negative, magnitude, out, min_digits);
}

// The most digits that `digits` can be asked for: the largest 64-bit value has as many.
inline constexpr int max_digits = 20;

// `value` in decimal, `-` first when negative, with at least `count` digits (zeros in
// front; the sign not counted): `digits(7, 2)` is "07". The text has room for every value
// and count. Precondition: 1 <= count <= max_digits (panics otherwise).
template <integer T>
[[nodiscard]] constexpr auto digits(T value, int count = 1) noexcept {
  if (count < 1 || count > max_digits)
    vtr::panic("charconv::digits: the count of digits must be 1 to 20");
  return text<max_digits + (std::is_signed_v<T> ? 1 : 0)>([&](std::span<char> out) {
    return format_integer(value, out, static_cast<std::size_t>(count));
  });
}

} // namespace vtr::charconv
