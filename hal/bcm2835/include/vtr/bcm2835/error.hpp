// What the drivers of this library that throw say went wrong (decision 0096): one domain,
// "bcm2835", and its codes. The clock outputs, the PWM and PCM controllers' own calls and
// the PL011's DMA throw these; the older drivers return their own error values.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::bcm2835 {

// The library's codes, the detail of what it throws. The kind each is thrown as is in the
// comment.
enum class error : std::uint8_t {
  bad_config = 1, // invalid_argument: a configuration the block cannot be given
  bad_pin,        // invalid_argument: the pin does not carry the signal
  bad_rate,       // invalid_argument: no divisor of the source comes to the rate
  too_fast,       // invalid_argument: a rate past what the manual allows the block
  in_use,         // state_conflict: a pin, generator or DMA channel somebody else has
  no_source,      // state_conflict: the clock's source is not running
  stuck,          // io_failure: the hardware did not do what it was told within its bound
};

constexpr const char* describe(error code) noexcept {
  switch (code) {
  case error::bad_config:
    return "bcm2835: a configuration the block cannot be given";
  case error::bad_pin:
    return "bcm2835: the pin does not carry the signal";
  case error::bad_rate:
    return "bcm2835: no divisor of the clock source comes to the rate";
  case error::too_fast:
    return "bcm2835: a clock rate past the block's limit";
  case error::in_use:
    return "bcm2835: the pin, clock generator or DMA channel is in use";
  case error::no_source:
    return "bcm2835: the clock source is not running";
  case error::stuck:
    return "bcm2835: the hardware did not respond within its bound";
  }
  return "bcm2835: unknown error";
}

inline constexpr error_domain errors{
    "bcm2835", [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return errors; }
constexpr errc to_errc(error code) noexcept {
  switch (code) {
  case error::bad_config:
  case error::bad_pin:
    return errc::invalid_argument;
  case error::bad_rate:
  case error::too_fast:
    return errc::out_of_range;
  case error::in_use:
    return errc::exists;
  case error::no_source:
    return errc::not_found;
  case error::stuck:
    return errc::timed_out;
  }
  return errc::io_failure;
}

} // namespace vtr::bcm2835
