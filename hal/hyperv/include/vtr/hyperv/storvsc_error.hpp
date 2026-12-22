// What the storage controller's side of the host did wrong (decision 0096). A domain of its
// own, so that an image with VMBus and no such controller does not link these texts. What the
// bus and the channel throw is in error.hpp's; what a read, write or flush throws is
// vtr::io's.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::hyperv {

// The controller's codes, the detail of what start(), find_disks() and open() throw.
enum class storvsc_error : std::uint16_t {
  no_version = 1, // the host refused every protocol version proposed
  refused,        // it answered no to what the driver cannot do without
  bad_reply,      // its answer cannot be true, or cannot be worked with
  no_disk,        // nothing is at the address
  not_a_disk,     // something else is: a DVD drive, say
  not_ready,      // the disk went on saying "later", or that it is another
  command_failed, // a question about the disk failed
};

constexpr const char* describe(storvsc_error code) noexcept {
  switch (code) {
  case storvsc_error::no_version:
    return "StorVSC: the host refused every version proposed";
  case storvsc_error::refused:
    return "StorVSC: the host refused a request";
  case storvsc_error::bad_reply:
    return "StorVSC: the host's answer makes no sense";
  case storvsc_error::no_disk:
    return "StorVSC: no disk at this address";
  case storvsc_error::not_a_disk:
    return "StorVSC: the device at this address is not a disk";
  case storvsc_error::not_ready:
    return "StorVSC: the disk does not become ready";
  case storvsc_error::command_failed:
    return "StorVSC: the disk failed a command";
  }
  return "StorVSC: unknown error";
}

inline constexpr error_domain storvsc_errors{"storvsc", [](std::uint16_t detail) noexcept {
                                               return describe(static_cast<storvsc_error>(detail));
                                             }};
constexpr const error_domain& domain_of(storvsc_error) noexcept { return storvsc_errors; }
constexpr errc to_errc(storvsc_error code) noexcept {
  switch (code) {
  case storvsc_error::no_version:
  case storvsc_error::not_a_disk:
    return errc::unsupported;
  case storvsc_error::bad_reply:
    return errc::protocol_violation;
  case storvsc_error::no_disk:
    return errc::not_connected;
  default:
    return errc::io_failure;
  }
}

} // namespace vtr::hyperv
