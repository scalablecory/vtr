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
// Both are exact big-decimal arithmetic in `src/` (decision 0109): freestanding, no
// tables, a short path for the common cases, and they use stack, not heap (see the
// README's "Limits and frames"). Each is its own object file.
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

} // namespace vtr::charconv
