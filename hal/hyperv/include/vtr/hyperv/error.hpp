// What hyperv throws (decision 0096): a feature the hypervisor does not offer, by name, and
// a hypercall's failure status. The status values are the TLFS's HV_STATUS, so a detail
// below 0x100 is the number the hypervisor returned.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::hyperv {

// The component's codes, the detail of what it throws.
enum class error : std::uint16_t {
  // Hypercall statuses.
  invalid_hypercall_code = 0x02,
  invalid_hypercall_input = 0x03,
  invalid_alignment = 0x04,
  invalid_parameter = 0x05,
  access_denied = 0x06,
  invalid_partition_state = 0x07,
  invalid_vp_index = 0x0e,
  invalid_port_id = 0x11,
  invalid_connection_id = 0x12,
  invalid_synic_state = 0x18,
  other_status = 0xff, // a status not listed here
  // What the hypervisor does not offer this partition.
  not_hyperv = 0x100,
  no_reference_counter,
  no_synic,
  no_synthetic_timers,
  no_hypercalls,
  no_vp_index,
  no_reference_tsc,
  no_post_messages,
  no_signal_events,
  // Refusals of this library's own.
  hypercall_page_refused, // the hypervisor did not enable the page
  bad_message,            // a message type or payload size that cannot be posted
};

constexpr const char* describe(error code) noexcept {
  switch (code) {
  case error::invalid_hypercall_code:
    return "Hyper-V: invalid hypercall code";
  case error::invalid_hypercall_input:
    return "Hyper-V: invalid hypercall input";
  case error::invalid_alignment:
    return "Hyper-V: hypercall input misaligned";
  case error::invalid_parameter:
    return "Hyper-V: invalid hypercall parameter";
  case error::access_denied:
    return "Hyper-V: hypercall access denied";
  case error::invalid_partition_state:
    return "Hyper-V: invalid partition state";
  case error::invalid_vp_index:
    return "Hyper-V: invalid virtual processor index";
  case error::invalid_port_id:
    return "Hyper-V: invalid port";
  case error::invalid_connection_id:
    return "Hyper-V: invalid connection";
  case error::invalid_synic_state:
    return "Hyper-V: the receiver's SynIC is not enabled";
  case error::other_status:
    return "Hyper-V: hypercall failed";
  case error::not_hyperv:
    return "not running on Hyper-V (no Hv#1 interface)";
  case error::no_reference_counter:
    return "Hyper-V: no partition reference counter";
  case error::no_synic:
    return "Hyper-V: no synthetic interrupt controller";
  case error::no_synthetic_timers:
    return "Hyper-V: no synthetic timers";
  case error::no_hypercalls:
    return "Hyper-V: no hypercall page";
  case error::no_vp_index:
    return "Hyper-V: no virtual processor index";
  case error::no_reference_tsc:
    return "Hyper-V: no reference TSC page";
  case error::no_post_messages:
    return "Hyper-V: may not post messages";
  case error::no_signal_events:
    return "Hyper-V: may not signal events";
  case error::hypercall_page_refused:
    return "Hyper-V: the hypercall page was not enabled";
  case error::bad_message:
    return "Hyper-V: a message that cannot be posted";
  }
  return "Hyper-V: unknown error";
}

inline constexpr error_domain hyperv_errors{
    "hyperv", [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return hyperv_errors; }
constexpr errc to_errc(error code) noexcept {
  if (code >= error::not_hyperv && code <= error::no_signal_events)
    return errc::unsupported;
  switch (code) {
  case error::invalid_alignment:
  case error::invalid_parameter:
  case error::invalid_hypercall_input:
  case error::invalid_vp_index:
  case error::bad_message:
    return errc::invalid_argument;
  case error::invalid_port_id:
  case error::invalid_connection_id:
    return errc::not_found;
  case error::invalid_hypercall_code:
    return errc::unsupported;
  default:
    return errc::io_failure;
  }
}

} // namespace vtr::hyperv
