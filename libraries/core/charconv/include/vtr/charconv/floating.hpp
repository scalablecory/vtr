// Doubles and floats to and from decimal text, exactly.
//
// - `to_double`, `to_float`: correctly rounded (round to nearest, ties to even) for any
//   number of digits and any exponent. The grammar: `-` optionally, digits with an optional
//   point (at least one digit on one side: "1.", ".5"), then optionally `e` or `E`, a sign
//   and digits; leading zeros allowed; no `+` first, no `inf`, `nan` or hex. A magnitude
//   over the largest number of the type is `out_of_range`; one under its smallest subnormal
//   rounds to a signed zero.
// - `fixed`: a number for people, with so many digits after the point.
// - `shortest`: the fewest digits that read back as the same number.
// - `format_double`, `format_float`: what `shortest` writes, into a buffer, formatted as
//   `std::to_chars` formats it (fixed or scientific, whichever is shorter; fixed on a tie;
//   "1e+22", "5e-324", "-0").
// - `format_fixed`: a given number of fraction digits, correctly rounded (to nearest,
//   ties to even, from the exact value), as glibc's `printf("%.*f")` writes it, of any
//   number and into a buffer.
// All are exact, freestanding and use stack, not heap (see the README's "Limits and
// frames"). They calculate with 128-bit powers of ten, from one table of 840 bytes
// (decisions 0109 and 0253); `format_fixed`, and reading a few long texts, with an exact
// decimal. Each is its own object file, so a program links only what it calls, and one that
// converts only integers (`integer.hpp`) none of them.
#pragma once

#include <cstddef>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/charconv/error.hpp>
#include <vtr/charconv/text.hpp>

namespace vtr::charconv {

// `text` (the whole of it) as the nearest double, ties to even. `invalid` when the text
// is not the grammar above; `out_of_range` when its magnitude rounds past the largest
// finite double.
[[nodiscard]] std::expected<double, error> to_double(std::string_view text) noexcept;

// The same for the nearest float. Not the same as `to_double` made a float: that rounds
// twice, and can end at the neighbour.
[[nodiscard]] std::expected<float, error> to_float(std::string_view text) noexcept;

// The longest text `format_double` writes: a sign, 17 digits, a point and "e-308"; and
// `format_float`: a sign, 9 digits, a point and "e-38".
inline constexpr std::size_t max_double_chars = 24;
inline constexpr std::size_t max_float_chars = 15;

// Writes the shortest text that `to_double` reads back as `value`, in `std::to_chars`'s
// form, to the start of `out`; returns its length. Precondition: `value` is finite
// (panics otherwise).
[[nodiscard]] std::size_t format_double(double value,
                                        std::span<char, max_double_chars> out) noexcept;

// The same for a float and `to_float`: 0.1f is "0.1", where `format_double` of it has the
// digits of the double, "0.10000000149011612".
[[nodiscard]] std::size_t format_float(float value, std::span<char, max_float_chars> out) noexcept;

// The most fraction digits `format_fixed` takes: a double's exact value has at most this
// many (the least subnormal, 2^-1074); more would be zeros.
inline constexpr int max_fraction_digits = 1074;

// The longest text `format_fixed` writes with `fraction_digits`: a sign, the 309 integer
// digits of the largest double, a point and the fraction.
constexpr std::size_t max_fixed_chars(int fraction_digits) noexcept {
  return 1 + 309 + 1 + static_cast<std::size_t>(fraction_digits);
}

// Writes `value` with exactly `fraction_digits` digits after the point (and no point for
// none), correctly rounded, to the start of `out`: "3.14", "-0.50", "1234" for 1234.5
// with none (a tie goes to even). A negative value that rounds to zero keeps its sign
// ("-0.00"), and a NaN or an infinity is "nan", "-nan", "inf" or "-inf", as `printf`
// writes them. Returns the length; 0, writing nothing, when `out` is too small.
// Precondition: 0 <= fraction_digits <= max_fraction_digits (panics otherwise).
[[nodiscard]] std::size_t format_fixed(double value, int fraction_digits,
                                       std::span<char> out) noexcept;

// The most digits after the point that `fixed` can be asked for. A double has 17 digits
// that mean something, so more would say nothing.
inline constexpr int max_places = 17;

// The size of a text of `fixed`: a sign, 17 digits, a point and `max_places` more.
inline constexpr std::size_t max_fixed_text = 1 + 17 + 1 + max_places;

namespace detail {
std::size_t write_fixed(double value, int places, std::span<char, max_fixed_text> out) noexcept;
std::size_t write_shortest(double value, std::span<char, max_double_chars> out) noexcept;
std::size_t write_shortest(float value, std::span<char, max_float_chars> out) noexcept;
} // namespace detail

// `value` with `places` digits after the point, rounded as `format_fixed` rounds:
// `fixed(2.0 / 3, 2)` is "0.67". From 1e17 on, up and down, it is rounded to 15 digits and
// has an exponent, whatever `places` is ("1e+300" and not 301 digits): such a text does not
// always read back as the same number, as one of `shortest` does. A NaN is "nan", an
// infinity "inf" or "-inf". The text has room for every value. Precondition:
// 0 <= places <= max_places (panics otherwise).
[[nodiscard]] inline text<max_fixed_text> fixed(double value, int places) noexcept {
  return text<max_fixed_text>(
      [&](std::span<char, max_fixed_text> out) { return detail::write_fixed(value, places, out); });
}

// The shortest text that reads back as `value` (`to_double`, `to_float`): 0.1 is "0.1",
// and so is 0.1f. 100000 is "1e+05": for people, use `fixed`. A NaN is "nan", an infinity
// "inf" or "-inf"; neither reads back.
[[nodiscard]] inline text<max_double_chars> shortest(double value) noexcept {
  return text<max_double_chars>(
      [&](std::span<char, max_double_chars> out) { return detail::write_shortest(value, out); });
}
[[nodiscard]] inline text<max_float_chars> shortest(float value) noexcept {
  return text<max_float_chars>(
      [&](std::span<char, max_float_chars> out) { return detail::write_shortest(value, out); });
}

} // namespace vtr::charconv
