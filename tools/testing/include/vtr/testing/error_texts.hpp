// What every describe(error) must hold, for the test beside each error enumeration: a text for
// each value, no two the same, each one line without a full stop at its end, and "unknown
// error" for a value that is not in the enumeration.
#pragma once

#include <string_view>

namespace vtr::testing {

// The first thing wrong with the texts of the values `first` to `last`, which are all there
// are, or "" when nothing is.
template <class Error>
[[nodiscard]] std::string_view error_text_fault(Error first, Error last) noexcept {
  const auto text = [](long long value) { return describe(static_cast<Error>(value)); };
  const long long from = static_cast<long long>(first), to = static_cast<long long>(last);
  constexpr std::string_view unknown = "unknown error";
  if (text(to + 1) == nullptr || text(to + 1) != unknown)
    return "a value past the last is not \"unknown error\"";
  for (long long value = from; value <= to; ++value) {
    if (text(value) == nullptr)
      return "a value has a null pointer";
    const std::string_view own = text(value);
    if (own.empty() || own == unknown)
      return "a value has no text";
    if (own.ends_with('.') || own.find('\n') != own.npos)
      return "a text ends in a full stop, or is more than a line";
    for (long long other = from; other < value; ++other)
      if (own == text(other))
        return own;
  }
  return "";
}

} // namespace vtr::testing
