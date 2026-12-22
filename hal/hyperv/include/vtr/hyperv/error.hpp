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
  // VMBus: what the host did, or did not do.
  no_vmbus = 0x200,  // nothing listens for a guest's first message
  no_common_version, // the host refused every version proposed
  contact_refused,   // the version was accepted, the connection was not
  bad_version_reply, // accepted, but without the connection the version calls for
  host_timeout,      // no answer in the time allowed
  host_unreachable,  // the host has no buffer for a message, however often tried
  share_refused,     // the host did not take the memory
  open_refused,      // the host did not open the channel
  ring_corrupt,      // the host wrote what cannot be true into a ring
  // VMBus: what the caller asked for.
  bus_connected, // connect() on a bus in use, or with an answer still outstanding
  bus_not_connected,
  offer_gone,        // rescinded, or from an earlier connection
  channel_in_use,    // the offer or the channel object is already open
  channel_ended,     // rescinded or closed
  too_many_shares,   // every gpadl_slot is taken
  bad_shared_memory, // not whole, aligned pages, too few, or too many
  packet_too_long,   // for this ring, however empty
  // A device on a channel: what the host's side of it did.
  no_nic_version = 0x300, // the network adapter refused every version proposed
  device_refused,         // it answered no to what the driver cannot do without
  bad_device_reply,       // its answer cannot be true, or cannot be worked with
  device_halted,          // it said that it stops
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
  case error::no_vmbus:
    return "VMBus: the host has none";
  case error::no_common_version:
    return "VMBus: the host refused every version proposed";
  case error::contact_refused:
    return "VMBus: the host refused the connection";
  case error::bad_version_reply:
    return "VMBus: the host's version reply names no connection";
  case error::host_timeout:
    return "VMBus: the host did not answer in time";
  case error::host_unreachable:
    return "VMBus: the host takes no messages";
  case error::share_refused:
    return "VMBus: the host refused the shared memory";
  case error::open_refused:
    return "VMBus: the host refused to open the channel";
  case error::ring_corrupt:
    return "VMBus: the host corrupted a ring";
  case error::bus_connected:
    return "VMBus: already connected, or an earlier attempt was not answered";
  case error::bus_not_connected:
    return "VMBus: not connected";
  case error::offer_gone:
    return "VMBus: the host withdrew the offer";
  case error::channel_in_use:
    return "VMBus: the channel is already open";
  case error::channel_ended:
    return "VMBus: the channel is closed";
  case error::too_many_shares:
    return "VMBus: no slot left for shared memory";
  case error::bad_shared_memory:
    return "VMBus: memory that cannot be shared";
  case error::packet_too_long:
    return "VMBus: a packet longer than the ring takes";
  case error::no_nic_version:
    return "NetVSC: the host refused every version proposed";
  case error::device_refused:
    return "Hyper-V: the device refused a request";
  case error::bad_device_reply:
    return "Hyper-V: the device's answer makes no sense";
  case error::device_halted:
    return "Hyper-V: the host halted the device";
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
  case error::bad_shared_memory:
    return errc::invalid_argument;
  case error::invalid_port_id:
  case error::invalid_connection_id:
  case error::no_vmbus:
  case error::offer_gone:
    return errc::not_found;
  case error::invalid_hypercall_code:
  case error::no_common_version:
  case error::no_nic_version:
    return errc::unsupported;
  case error::bad_device_reply:
  case error::bad_version_reply:
  case error::ring_corrupt:
    return errc::protocol_violation;
  case error::host_timeout:
    return errc::timed_out;
  case error::bus_connected:
    return errc::already_connected;
  case error::bus_not_connected:
    return errc::not_connected;
  case error::channel_in_use:
    return errc::exists;
  case error::channel_ended:
    return errc::closed;
  case error::too_many_shares:
    return errc::no_space;
  case error::packet_too_long:
    return errc::message_too_long;
  default:
    return errc::io_failure;
  }
}

} // namespace vtr::hyperv
