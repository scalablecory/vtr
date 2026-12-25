// The words that `fixed` and `shortest` write for what is no finite number. Not part of
// the API.
#pragma once

#include <cstddef>

namespace vtr::charconv::detail {

constexpr bool is_finite(double value) noexcept { return value - value == 0; }

// "nan" without its sign, which the processor and not the program chooses; "inf" or "-inf".
inline std::size_t write_not_finite(double value, char* out) noexcept {
  const bool negative = value < 0;
  const char* const word = value != value ? "nan" : negative ? "-inf" : "inf";
  const std::size_t length = negative ? 4 : 3;
  __builtin_memcpy(out, word, length);
  return length;
}

} // namespace vtr::charconv::detail
