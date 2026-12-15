// Why a text did not convert to a number. Both are values, never a throw: number text
// comes from peers at line rate (decision 0096 item 4), and a value outside the asked type
// is an outcome the caller maps (a 400, a refused field). `domain_of` and `to_errc` are
// here so a caller that does want to throw one (a configuration value it cannot start
// without) can `vtr::raise` it.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::charconv {

// Why `to_integer` or `to_double` refused a text.
enum class error : std::uint8_t {
  invalid = 1,  // not the grammar (a stray byte, no digits, an empty text, a sign not allowed)
  out_of_range, // the grammar, but the value does not fit the asked type
};

// A static English description of `code` ("unknown" outside the enum).
constexpr const char* describe(error code) noexcept {
  switch (code) {
  case error::invalid:
    return "invalid number";
  case error::out_of_range:
    return "number out of range";
  }
  return "unknown";
}

inline constexpr vtr::error_domain charconv_error_domain{
    "charconv", [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const vtr::error_domain& domain_of(error) noexcept { return charconv_error_domain; }

// `invalid` is `malformed`; `out_of_range` is `out_of_range`.
constexpr vtr::errc to_errc(error code) noexcept {
  return code == error::out_of_range ? vtr::errc::out_of_range : vtr::errc::malformed;
}

} // namespace vtr::charconv
