// Integers to and from decimal text, for every integer type up to 64 bits. Header-only
// and constexpr, so a program that converts only integers links no floating-point code
// (`floating.hpp` is separate, and its bodies are in `src/`).
//
// - `to_integer<T>`: a whole text of decimal digits, `-` first only for a signed `T`;
//   leading zeros allowed ("007" is 7), no `+`, no spaces, no other base. Exact; a value
//   outside `T` is `out_of_range`, and any other text `invalid` (which wins when both
//   hold: "99999999999999999999x" is `invalid`).
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <string_view>
#include <type_traits>
#include <vtr/charconv/error.hpp>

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

} // namespace vtr::charconv
