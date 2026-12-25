// JSON numbers (RFC 8259 6) to C++ arithmetic types, exactly.
//
// The reader hands a number token over as its text; these check RFC 8259 6's grammar (no
// leading zeros, no `+`, no `inf`, `nan` or hex) and have `charconv` convert the value:
// - `to_integer<T>`: the integer grammar alone (`-?(0|[1-9][0-9]*)`), exact, any width
//   and signedness. A fraction or exponent is `not_integer`, even when the value is whole
//   ("1.0", "1e2"); a value outside `T` is `out_of_range` (decision 0108 item 5).
// - `to_double`: correctly rounded (`charconv::to_double`). A magnitude over the largest
//   double is `out_of_range` (JSON has no infinities); one under the smallest subnormal
//   rounds to a signed zero.
// - `to_float`: the same for a float.
// The writer writes a double with `charconv::format_double`, a float with `format_float`.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>
#include <type_traits>
#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/json/error.hpp>

namespace vtr::json {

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
template <charconv::integer T>
constexpr std::expected<T, error> to_integer(std::string_view text) noexcept {
  const detail::number_extent extent = detail::scan_number(text);
  if (extent.end != text.size() || text.empty())
    return std::unexpected(error::invalid_number);
  if (extent.integer_end != extent.end)
    return std::unexpected(error::not_integer);
  if constexpr (std::is_unsigned_v<T>) {
    if (text[0] == '-') // the grammar's only negative zero is "-0"
      return text.size() == 2 && text[1] == '0' ? std::expected<T, error>(T{0})
                                                : std::unexpected(error::out_of_range);
  }
  const std::expected<T, charconv::error> value = charconv::to_integer<T>(text);
  if (!value.has_value()) // the grammar is checked: only the range is left
    return std::unexpected(error::out_of_range);
  return *value;
}

// `text` (a whole number token) as the nearest double, ties to even. `invalid_number`
// when the text is not RFC 8259 6's grammar; `out_of_range` when its magnitude rounds
// past the largest finite double.
[[nodiscard]] inline std::expected<double, error> to_double(std::string_view text) noexcept {
  const detail::number_extent extent = detail::scan_number(text);
  if (extent.end == 0 || extent.end != text.size())
    return std::unexpected(error::invalid_number);
  const std::expected<double, charconv::error> value = charconv::to_double(text);
  if (!value.has_value()) // the grammar is checked: only the range is left
    return std::unexpected(error::out_of_range);
  return *value;
}

// The same as the nearest float, rounded once, from the text.
[[nodiscard]] inline std::expected<float, error> to_float(std::string_view text) noexcept {
  const detail::number_extent extent = detail::scan_number(text);
  if (extent.end == 0 || extent.end != text.size())
    return std::unexpected(error::invalid_number);
  const auto value = charconv::to_float(text);
  if (!value.has_value())
    return std::unexpected(error::out_of_range);
  return *value;
}

} // namespace vtr::json
