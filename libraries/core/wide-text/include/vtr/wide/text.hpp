// Wide numbers as text, and back, with vtr::charconv's kinds of answer:
//
//   std::printf("52! = %s\n", wide::text(orders).c_str());
//
//   const auto typed = wide::from_text<wide::uint256>(argv[1]);
//   if (!typed)
//     std::puts(vtr::charconv::describe(typed.error()));
//
// In a component of its own (`vtr::wide-text`), so that who only calculates with wide
// numbers does not need `charconv`. Nothing allocates and nothing throws; both work in
// constants.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/charconv/error.hpp>
#include <vtr/charconv/text.hpp>
#include <vtr/wide/wide.hpp>

namespace vtr::wide {

namespace detail {
// The digits of the largest number of so many bits: log10(2) is just under 0.30103.
constexpr std::size_t most_digits(std::size_t bits) noexcept { return bits * 30103 / 100000 + 1; }

// value = value * factor + digits. Returns true when that does not fit, and `value` is then
// of no use.
template <std::size_t Bits>
constexpr bool append_digits(UInt<Bits>& value, limb factor, limb digits) noexcept {
  limb carry = digits;
  for (limb& part : value.w) {
    const dlimb sum = static_cast<dlimb>(part) * factor + carry; // at most B^2 - B
    part = static_cast<limb>(sum);
    carry = static_cast<limb>(sum >> limb_bits);
  }
  return carry != 0;
}

// The digits of `text`, all of it, as a number; the errors are from_text()'s.
template <std::size_t Bits>
constexpr std::expected<UInt<Bits>, charconv::error> read_digits(std::string_view text) noexcept {
  if (text.empty())
    return std::unexpected(charconv::error::invalid);
  constexpr limb most = ~limb{0} / 10; // past it, a limb has no room for one more digit
  UInt<Bits> value;
  bool too_large = false;      // the rest is then only checked for digits
  limb digits = 0, factor = 1; // the digits not in `value` yet, and 10 to their count
  for (const char c : text) {
    if (c < '0' || c > '9')
      return std::unexpected(charconv::error::invalid);
    digits = digits * 10 + static_cast<limb>(c - '0');
    factor *= 10;
    if (factor > most) {
      too_large |= append_digits(value, factor, digits);
      digits = 0;
      factor = 1;
    }
  }
  too_large |= append_digits(value, factor, digits);
  if (too_large)
    return std::unexpected(charconv::error::out_of_range);
  return value;
}

// What from_text() reads: UInt and Int of any width.
template <class Number>
struct reader;
template <std::size_t Bits>
struct reader<UInt<Bits>> {
  static constexpr std::expected<UInt<Bits>, charconv::error> read(std::string_view text) noexcept {
    return read_digits<Bits>(text);
  }
};
template <std::size_t Bits>
struct reader<Int<Bits>> {
  static constexpr std::expected<Int<Bits>, charconv::error> read(std::string_view text) noexcept {
    const bool negative = text.starts_with('-');
    const auto size = read_digits<Bits>(negative ? text.substr(1) : text);
    if (!size)
      return std::unexpected(size.error());
    const Int<Bits> value(negative ? -*size : *size);
    if (value.negative() != negative && !size->is_zero())
      return std::unexpected(charconv::error::out_of_range);
    return value;
  }
};
} // namespace detail

// The number in decimal, `-` first when it is negative, in an object with room for every
// value of its width (vtr/charconv/text.hpp says how long its characters last). For widths
// up to 832 bits; `to_chars` writes wider numbers into an array of yours.
template <std::size_t Bits>
[[nodiscard]] constexpr charconv::text<detail::most_digits(Bits)>
text(const UInt<Bits>& value) noexcept {
  return charconv::text<detail::most_digits(Bits)>([&](std::span<char> out) {
    return static_cast<std::size_t>(to_chars(out.data(), out.data() + out.size(), value) -
                                    out.data());
  });
}
template <std::size_t Bits>
[[nodiscard]] constexpr charconv::text<detail::most_digits(Bits - 1) + 1>
text(const Int<Bits>& value) noexcept {
  return charconv::text<detail::most_digits(Bits - 1) + 1>([&](std::span<char> out) {
    return static_cast<std::size_t>(to_chars(out.data(), out.data() + out.size(), value) -
                                    out.data());
  });
}

// `text`, all of it, as a `Number` (`uint256`, `Int<192>`), by the rules of
// `charconv::to_integer`: digits, and a `-` first for an `Int`. `invalid` for anything
// else, the empty text included; `out_of_range` for a number that does not fit.
//
// Every character is looked at, however long the text is.
template <class Number>
[[nodiscard]] constexpr std::expected<Number, charconv::error>
from_text(std::string_view text) noexcept {
  return detail::reader<Number>::read(text);
}

} // namespace vtr::wide
