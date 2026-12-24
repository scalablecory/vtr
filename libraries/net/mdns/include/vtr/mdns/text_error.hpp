// What is wrong with a name or a service that a program gives mdns: the codes of the
// invalid_argument that a browse_table throws, and that whoever wraps a responder can throw
// (the responder itself answers false, names.hpp).
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::mdns {

// Which text is wrong, or how.
enum class text_error : std::uint8_t {
  host_name,         // not a valid_hostname()
  service_name,      // missing, over 63 bytes, or with a control character
  service_type,      // not a valid_service_type()
  service_text,      // its TXT data is no valid_txt()
  too_many_services, // more than there are places for
  too_long,          // the names and the text do not fit one message
};

[[nodiscard]] constexpr const char* describe(text_error why) noexcept {
  switch (why) {
  case text_error::host_name:
    return "a host name has 1 to 50 letters, digits and hyphens, and no hyphen at its ends";
  case text_error::service_name:
    return "a service's name has 1 to 63 bytes, and no control character";
  case text_error::service_type:
    return "a service's type is written _name._tcp or _name._udp, the name with at most 15 "
           "letters, digits and hyphens";
  case text_error::service_text:
    return "a service's text is not made of strings that begin with their length";
  case text_error::too_many_services:
    return "there are more services than places for them";
  case text_error::too_long:
    break;
  }
  return "the services' names and texts together do not fit one message";
}

inline constexpr vtr::error_domain text_error_domain{
    "mdns text",
    [](std::uint16_t detail) noexcept { return describe(static_cast<text_error>(detail)); }};
constexpr const vtr::error_domain& domain_of(text_error) noexcept { return text_error_domain; }
constexpr vtr::errc to_errc(text_error) noexcept { return vtr::errc::invalid_argument; }

} // namespace vtr::mdns
