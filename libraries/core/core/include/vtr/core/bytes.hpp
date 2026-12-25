// A number of its bytes, and its bytes of a number (decision 0243, rule 5):
//
//   const auto steps = vtr::from_be<std::int16_t>(two_bytes);          // most significant first
//   const auto y = vtr::from_be<std::int16_t>(std::span(six_bytes).subspan<2, 2>());
//   co_await i2c::write_register(chip, 0x20, vtr::to_be(count));
//
// `be` is big-endian, the most significant byte first, and `le` little-endian. The bytes are
// an array or a span whose length the compiler knows, and it has to be the number's. For a
// place in a longer buffer, given by a pointer, there is `endian.hpp`. All of it is constexpr.
#pragma once

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <span>
#include <type_traits>

namespace vtr {

// The numbers that travel as bytes: every integer except bool, which has only two values.
template <class T>
concept wire_integer = std::integral<T> && !std::same_as<std::remove_cv_t<T>, bool>;

namespace detail {
template <class T, std::endian Order, std::size_t N>
constexpr T number_of(std::span<const std::byte, N> bytes) noexcept {
  static_assert(N == sizeof(T),
                "the bytes are not as many as the number has, or a span's length is not in "
                "its type: take them with first<N>() or subspan<At, N>()");
  std::array<std::byte, sizeof(T)> whole{};
  for (std::size_t i = 0; i < sizeof(T); ++i)
    whole[i] = bytes[i];
  const T number = std::bit_cast<T>(whole);
  return Order == std::endian::native ? number : std::byteswap(number);
}
template <std::endian Order, class T>
constexpr std::array<std::byte, sizeof(T)> bytes_of(T number) noexcept {
  return std::bit_cast<std::array<std::byte, sizeof(T)>>(
      Order == std::endian::native ? number : std::byteswap(number));
}
} // namespace detail

template <wire_integer T, std::size_t N>
[[nodiscard]] constexpr T from_be(const std::array<std::byte, N>& bytes) noexcept {
  return detail::number_of<T, std::endian::big>(std::span<const std::byte, N>(bytes));
}
template <wire_integer T, std::size_t N>
[[nodiscard]] constexpr T from_le(const std::array<std::byte, N>& bytes) noexcept {
  return detail::number_of<T, std::endian::little>(std::span<const std::byte, N>(bytes));
}
// The same of a part of an array. A span whose length is not in its type is refused.
template <wire_integer T, class Byte, std::size_t N>
  requires std::same_as<std::remove_const_t<Byte>, std::byte>
[[nodiscard]] constexpr T from_be(std::span<Byte, N> bytes) noexcept {
  return detail::number_of<T, std::endian::big>(std::span<const std::byte, N>(bytes));
}
template <wire_integer T, class Byte, std::size_t N>
  requires std::same_as<std::remove_const_t<Byte>, std::byte>
[[nodiscard]] constexpr T from_le(std::span<Byte, N> bytes) noexcept {
  return detail::number_of<T, std::endian::little>(std::span<const std::byte, N>(bytes));
}

// As many bytes as the number's type has: a literal is an int, so say
// `to_be(std::uint16_t{5})`.
template <wire_integer T>
[[nodiscard]] constexpr std::array<std::byte, sizeof(T)> to_be(T number) noexcept {
  return detail::bytes_of<std::endian::big>(number);
}
template <wire_integer T>
[[nodiscard]] constexpr std::array<std::byte, sizeof(T)> to_le(T number) noexcept {
  return detail::bytes_of<std::endian::little>(number);
}

} // namespace vtr
