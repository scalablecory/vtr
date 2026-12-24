// Hexadecimal text for digests, signatures and keys, and back (decision 0242 item 5). No
// branch and no index depends on a digit: a key may be kept as text. That a text holds
// something else than digits is public. Neither result is wiped when it dies.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/crypto/detail/declassify.hpp>

namespace vtr::crypto {

// The digits of N bytes, in lower case, inside the object.
template <std::size_t N>
struct hex_text {
  std::array<char, 2 * N> digits;
  [[nodiscard]] constexpr std::string_view view() const noexcept {
    return {digits.data(), digits.size()};
  }
  constexpr operator std::string_view() const noexcept { return view(); }
};

namespace detail {
// The digit of `value`, 0 to 15.
constexpr char hex_digit(unsigned value) noexcept {
  // 9 - value wraps for 10 to 15 only; its high bits then add the way from ':' to 'a'.
  return static_cast<char>('0' + value + (((9u - value) >> 8) & ('a' - '0' - 10)));
}
// The value of the digit `c`, 0 to 15, or 256 when it is none.
constexpr unsigned hex_value(char c) noexcept {
  const unsigned u = static_cast<unsigned char>(c);
  const unsigned number = u ^ '0';                   // 0 to 9 for a digit
  const unsigned letter = (u & ~0x20u) - ('A' - 10); // 10 to 15 for a letter in either case
  const unsigned is_number = (number - 10) >> 8;     // all ones below 10, else 0
  const unsigned is_letter = ((letter - 16) ^ (letter - 10)) >> 8; // all ones for 10 to 15
  return (is_number & number) | (is_letter & letter & 0xff) | (~(is_number | is_letter) & 0x100);
}
} // namespace detail

// The digits of `bytes`.
template <std::size_t N>
  requires(N != std::dynamic_extent)
[[nodiscard]] constexpr hex_text<N> hex(std::span<const std::byte, N> bytes) noexcept {
  hex_text<N> out;
  for (std::size_t i = 0; i < N; ++i) {
    const auto b = std::to_integer<unsigned>(bytes[i]);
    out.digits[2 * i] = detail::hex_digit(b >> 4);
    out.digits[2 * i + 1] = detail::hex_digit(b & 15);
  }
  return out;
}
template <std::size_t N>
[[nodiscard]] constexpr hex_text<N> hex(const std::array<std::byte, N>& bytes) noexcept {
  return hex(std::span<const std::byte, N>(bytes));
}

// The N bytes that `text` writes in exactly 2 N digits, of either case. Nothing for another
// length or another character.
template <std::size_t N>
[[nodiscard]] constexpr std::optional<std::array<std::byte, N>>
from_hex(std::string_view text) noexcept {
  if (text.size() != 2 * N)
    return std::nullopt;
  std::array<std::byte, N> out{};
  unsigned seen = 0;
  for (std::size_t i = 0; i < N; ++i) {
    const unsigned high = detail::hex_value(text[2 * i]);
    const unsigned low = detail::hex_value(text[2 * i + 1]);
    seen |= high | low;
    out[i] = static_cast<std::byte>((high << 4) | (low & 15));
  }
  bool other = (seen & 0x100) != 0;
  detail::declassify(other);
  if (other)
    return std::nullopt;
  return out;
}

} // namespace vtr::crypto
