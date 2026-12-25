// Why there is no resampler for two rates, in words for the person who runs the program.
#pragma once
#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::signal_resample {
// `rate`: one of the two is no number, below 1 or above `most_rate`; `ratio`: one is more than
// `most_ratio` times the other; `channels`: none, or more than there is room for.
enum class error : std::uint8_t { rate, ratio, channels };

[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::rate:
    return "a sample rate is from 1 to 4000000 a second";
  case error::ratio:
    return "one sample rate is more than 256 times the other";
  case error::channels:
    return "no channels, or more than the resampler has room for";
  }
  return "unknown error";
}

inline constexpr error_domain signal_resample_error_domain{
    "signal-resample",
    [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return signal_resample_error_domain; }
constexpr errc to_errc(error) noexcept { return errc::invalid_argument; }
} // namespace vtr::signal_resample
