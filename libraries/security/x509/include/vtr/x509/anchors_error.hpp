// Why the system's list of trusted authorities could not be had: what `system_anchors` of
// x509-linux and of x509-windows throws (decision 0242 item 15). It throws, because a list of
// nobody would look like a server that is not to be believed.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::x509 {

// What is wrong with the list, as the detail of the vtr failure that is thrown.
enum class anchors_error : std::uint8_t {
  no_list,    // there is none, or not one certificate in it can be read
  unreadable, // it is there, and the system does not give it out
  too_large,  // over the limits of `read_pem`
};

[[nodiscard]] constexpr const char* describe(anchors_error why) noexcept {
  switch (why) {
  case anchors_error::no_list:
    return "this system has no list of the authorities that it trusts, or an empty one";
  case anchors_error::unreadable:
    return "this system's list of the authorities that it trusts cannot be read";
  case anchors_error::too_large:
    return "this system's list of the authorities that it trusts is too long";
  }
  return "unknown error";
}

inline constexpr error_domain anchors_error_domain{
    "x509 anchors",
    [](std::uint16_t detail) noexcept { return describe(static_cast<anchors_error>(detail)); }};
constexpr const error_domain& domain_of(anchors_error) noexcept { return anchors_error_domain; }

// Thrown as state_conflict, io_failure and out_of_space, in this order.
constexpr errc to_errc(anchors_error why) noexcept {
  switch (why) {
  case anchors_error::no_list:
    return errc::not_found;
  case anchors_error::unreadable:
    return errc::io_failure;
  case anchors_error::too_large:
    break;
  }
  return errc::no_space;
}

} // namespace vtr::x509
