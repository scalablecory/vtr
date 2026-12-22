// What the network adapter's side of the host did wrong (decision 0096). A domain of its own,
// so that an image with VMBus and no adapter does not link these texts. What the bus and the
// channel throw is in error.hpp's.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::hyperv {

// The adapter's codes, the detail of what it throws.
enum class netvsc_error : std::uint16_t {
  no_version = 1, // the host refused every NVSP version proposed
  refused,        // it answered no to what the driver cannot do without
  bad_reply,      // its answer cannot be true, or cannot be worked with
  halted,         // it said that it stops
};

constexpr const char* describe(netvsc_error code) noexcept {
  switch (code) {
  case netvsc_error::no_version:
    return "NetVSC: the host refused every version proposed";
  case netvsc_error::refused:
    return "NetVSC: the host refused a request";
  case netvsc_error::bad_reply:
    return "NetVSC: the host's answer makes no sense";
  case netvsc_error::halted:
    return "NetVSC: the host halted the adapter";
  }
  return "NetVSC: unknown error";
}

inline constexpr error_domain netvsc_errors{"netvsc", [](std::uint16_t detail) noexcept {
                                              return describe(static_cast<netvsc_error>(detail));
                                            }};
constexpr const error_domain& domain_of(netvsc_error) noexcept { return netvsc_errors; }
constexpr errc to_errc(netvsc_error code) noexcept {
  switch (code) {
  case netvsc_error::no_version:
    return errc::unsupported;
  case netvsc_error::bad_reply:
    return errc::protocol_violation;
  default:
    return errc::io_failure;
  }
}

} // namespace vtr::hyperv
