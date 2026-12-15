// JSON numbers (RFC 8259 6) to and from C++ arithmetic types, exactly.
//
// The reader hands a number token over as its text; these turn that text into a value:
// - `to_integer<T>`: the integer grammar alone (`-?(0|[1-9][0-9]*)`), exact, any width
//   and signedness. A fraction or exponent is `not_integer`, even when the value is whole
//   ("1.0", "1e2"); a value outside `T` is `out_of_range` (decision 0108 item 5).
// - `to_double`: correctly rounded (round to nearest, ties to even) for any number of
//   digits and any exponent. A magnitude over the largest double is `out_of_range` (JSON
//   has no infinities); one under the smallest subnormal rounds to a signed zero.
// - `format_double`: the shortest text that reads back to the same double, formatted as
//   `std::to_chars(char*, char*, double)` formats it (fixed or scientific, whichever is
//   shorter; fixed on a tie; "1e+22", "5e-324", "-0"). The caller refuses NaN and
//   infinities first (the writer does).
// Both conversions of doubles are exact big-decimal arithmetic in `src/` (decision 0109):
// freestanding, no tables, a short path for the common cases, and they use stack, not
// heap (see the README's "Limits and frames").
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <string_view>
#include <vtr/json/error.hpp>

namespace vtr::json {

// The longest text `format_double` writes: a sign, 17 digits, a point and "e-308".
inline constexpr std::size_t max_double_chars = 24;

namespace detail {

// The extent of a JSON number at the start of `text`: where the integer part ends, and
// where the whole number ends. `end == 0` when the text does not start with a number.
struct number_extent {
  std::size_t integer_end = 0;
  std::size_t end = 0;
};

constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

// Scans RFC 8259 6's `number` from the start of `text` (stops before the first byte that
// cannot continue it). A leading zero followed by a digit is refused (end == 0).
constexpr number_extent scan_number(std::string_view text) noexcept {
  std::size_t at = 0;
  const std::size_t size = text.size();
  const auto digits = [&] { // one or more
    if (at == size || !is_digit(text[at]))
      return false;
    while (at < size && is_digit(text[at]))
      ++at;
    return true;
  };
  if (at < size && text[at] == '-')
    ++at;
  if (at < size && text[at] == '0') {
    ++at;
    if (at < size && is_digit(text[at]))
      return {};
  } else if (!digits()) {
    return {};
  }
  const std::size_t integer_end = at;
  if (at < size && text[at] == '.') {
    ++at;
    if (!digits())
      return {};
  }
  if (at < size && (text[at] == 'e' || text[at] == 'E')) {
    ++at;
    if (at < size && (text[at] == '+' || text[at] == '-'))
      ++at;
    if (!digits())
      return {};
  }
  return {integer_end, at};
}

} // namespace detail

// `text` (a whole number token, nothing around it) as a `T`. `invalid_number` when the
// text is not RFC 8259 6's grammar, `not_integer` when it has a fraction or exponent,
// `out_of_range` when the value does not fit `T`. "-0" is 0 for every `T`.
template <std::integral T>
  requires(!std::same_as<T, bool>)
constexpr std::expected<T, error> to_integer(std::string_view text) noexcept {
  const detail::number_extent extent = detail::scan_number(text);
  if (extent.end != text.size() || text.empty())
    return std::unexpected(error::invalid_number);
  if (extent.integer_end != extent.end)
    return std::unexpected(error::not_integer);
  const bool negative = text[0] == '-';
  std::uint64_t magnitude = 0;
  for (std::size_t i = negative ? 1 : 0; i < text.size(); ++i) {
    const auto digit = static_cast<std::uint64_t>(text[i] - '0');
    if (magnitude > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
      return std::unexpected(error::out_of_range);
    magnitude = magnitude * 10 + digit;
  }
  if (!negative) {
    if (magnitude > static_cast<std::uint64_t>(std::numeric_limits<T>::max()))
      return std::unexpected(error::out_of_range);
    return static_cast<T>(magnitude);
  }
  if (magnitude == 0)
    return T{0};
  if constexpr (std::is_unsigned_v<T>) {
    return std::unexpected(error::out_of_range);
  } else {
    // -min() as an unsigned magnitude, computed without overflowing T.
    const std::uint64_t limit =
        static_cast<std::uint64_t>(-(std::numeric_limits<T>::min() + 1)) + 1;
    if (magnitude > limit)
      return std::unexpected(error::out_of_range);
    return static_cast<T>(-static_cast<T>(magnitude - 1) - 1);
  }
}

// `text` (a whole number token) as the nearest double, ties to even. `invalid_number`
// when the text is not RFC 8259 6's grammar; `out_of_range` when its magnitude rounds
// past the largest finite double.
[[nodiscard]] std::expected<double, error> to_double(std::string_view text) noexcept;

// Writes the shortest text that `to_double` reads back as `value`, in `std::to_chars`'s
// form, to the start of `out`; returns its length. Precondition: `value` is finite
// (panics otherwise).
std::size_t format_double(double value, std::span<char, max_double_chars> out) noexcept;

} // namespace vtr::json
