// What `to_double` and `to_float` share, and `format_double` and `format_float`: the text
// on one side, the bits of a binary format on the other. Not part of the API.
//
// Reading: the first 19 significant digits and an exponent are read into integers. A number
// that people write ("12.25") then takes one division (`short_value`); for any other
// `nearest_bits` rounds them (powers.hpp). That is the whole answer when the text has no
// more digits. When digits other than zero were left out, the number lies between the 19
// digits and the same digits plus one in the last place: if both round to the same value,
// so does the number. Else, for about one long text in a thousand of a double's, it goes
// through the decimal (`exact_bits`).
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <type_traits>
#include <vtr/charconv/detail/powers.hpp>
#include <vtr/charconv/error.hpp>

namespace vtr::charconv::detail {

// The most significant digits that always fit in 64 bits.
inline constexpr int kept_digits = 19;

// What a text says. The value is `significand` * 10^`exponent`, or a little more when
// `more_digits`; then the significand has all of `kept_digits`.
struct parsed {
  std::uint64_t significand = 0;
  int exponent = 0;
  bool negative = false;
  bool more_digits = false; // digits other than zero were left out
};

// Reads the whole of `text`; whether it is floating.hpp's grammar:
// `-?(D+(\.D*)?|\.D+)([eE][+-]?D+)?`.
bool parse(std::string_view text, parsed& out) noexcept;

// The bits of a text whose first digits did not decide them, without its sign: rounded from
// all of its digits. `exponent` is that of `parsed`.
std::uint64_t exact_bits(std::string_view text, int exponent, binary_format format) noexcept;

// The value of a number with few digits (Clinger 1990), or no value: a significand and a
// power of five that `Float` both holds exactly are multiplied or divided once, which
// rounds correctly, and then scaled by a power of two, which is exact.
template <class Float, class Bits>
std::optional<Float> short_value(const parsed& number, binary_format format) noexcept {
  const std::uint64_t max_exact = std::uint64_t{1} << (format.fraction_bits + 1);
  constexpr int greatest = sizeof(Float) == 8 ? 22 : 10; // 5^22 < 2^53, 5^10 < 2^24
  if (number.more_digits || number.significand > max_exact || number.exponent < -greatest ||
      number.exponent > greatest)
    return std::nullopt;
  const int power = number.exponent < 0 ? -number.exponent : number.exponent;
  const auto five = static_cast<Float>(powers_of_five[static_cast<unsigned>(power)]);
  const auto scale = std::bit_cast<Float>(
      static_cast<Bits>(static_cast<Bits>(number.exponent + 1 - format.least_exponent)
                        << format.fraction_bits)); // 2^exponent
  const auto value = static_cast<Float>(number.significand);
  const Float result = (number.exponent < 0 ? value / five : value * five) * scale;
  return number.negative ? -result : result;
}

// The body of `to_double` and `to_float`.
template <class Float>
std::expected<Float, error> read(std::string_view text) noexcept {
  constexpr bool is_double = sizeof(Float) == 8;
  using bits_type = std::conditional_t<is_double, std::uint64_t, std::uint32_t>;
  constexpr binary_format format = is_double ? binary64 : binary32;
  parsed number;
  if (!parse(text, number))
    return std::unexpected(error::invalid);
  if (const std::optional<Float> value = short_value<Float, bits_type>(number, format))
    return *value;
  std::uint64_t bits = nearest_bits(number.significand, number.exponent, format);
  if (number.more_digits && bits != nearest_bits(number.significand + 1, number.exponent, format))
    bits = exact_bits(text, number.exponent, format);
  if (bits >> format.fraction_bits == static_cast<unsigned>(format.infinity_exponent))
    return std::unexpected(error::out_of_range);
  const auto sign = static_cast<bits_type>(bits_type{number.negative} << (sizeof(Float) * 8 - 1));
  return std::bit_cast<Float>(static_cast<bits_type>(static_cast<bits_type>(bits) | sign));
}

// Writes the shortest text of the number with these bits (without a sign), and `-` first when
// `negative`, to `out`, as `std::to_chars` lays it out; its length. Panics on a NaN or an
// infinity.
std::size_t shortest_text(std::uint64_t bits, bool negative, binary_format format,
                          char* out) noexcept;

} // namespace vtr::charconv::detail
