// Doubles to and from decimal text, exactly.
//
// - `to_double`: correctly rounded (round to nearest, ties to even) for any number of
//   digits and any exponent. The grammar: `-` optionally, digits with an optional point
//   (at least one digit on one side: "1.", ".5"), then optionally `e` or `E`, a sign and
//   digits; leading zeros allowed; no `+` first, no `inf`, `nan` or hex. A magnitude over
//   the largest double is `out_of_range`; one under the smallest subnormal rounds to a
//   signed zero.
// - `format_double`: the shortest text that reads back to the same double, formatted as
//   `std::to_chars(char*, char*, double)` formats it (fixed or scientific, whichever is
//   shorter; fixed on a tie; "1e+22", "5e-324", "-0").
// - `format_fixed`: a given number of fraction digits, correctly rounded (to nearest,
//   ties to even, from the exact value), as glibc's `printf("%.*f")` writes it.
// All are exact, freestanding and use stack, not heap (see the README's "Limits and
// frames"). The first two calculate with 128-bit powers of ten, from one table of 840
// bytes (decisions 0109 and 0253); `format_fixed`, and `to_double` for a few long texts,
// with an exact decimal. Each is its own object file, so a program links only what it
// calls, and one that converts only integers (`integer.hpp`) none of them.
#pragma once

#include <cstddef>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/charconv/error.hpp>

namespace vtr::charconv {

// The longest text `format_double` writes: a sign, 17 digits, a point and "e-308".
inline constexpr std::size_t max_double_chars = 24;

// `text` (the whole of it) as the nearest double, ties to even. `invalid` when the text
// is not the grammar above; `out_of_range` when its magnitude rounds past the largest
// finite double.
[[nodiscard]] std::expected<double, error> to_double(std::string_view text) noexcept;

// Writes the shortest text that `to_double` reads back as `value`, in `std::to_chars`'s
// form, to the start of `out`; returns its length. Precondition: `value` is finite
// (panics otherwise).
std::size_t format_double(double value, std::span<char, max_double_chars> out) noexcept;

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
std::size_t format_fixed(double value, int fraction_digits, std::span<char> out) noexcept;

} // namespace vtr::charconv
