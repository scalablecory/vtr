// What a program on Hyper-V hears when its machine lacks something or the host is silent
// (decision 0265, item 8): texts that name the device. They are for the calls that take a
// `guest`, in a domain of their own, so that an image without those does not link them. The
// calls below pass on what the bus and the drivers throw otherwise (error.hpp, storvsc_error.hpp,
// netvsc_error.hpp).
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::hyperv {

// The guest layer's codes.
enum class guest_error : std::uint16_t {
  no_controller = 1, // the machine has none of the device
  no_clock,
  no_memory,  // the page heap has none to share with the host
  bus_silent, // the host said nothing for as long as it was given
  controller_silent,
  disk_silent,
  adapter_silent,
  clock_silent,
  memory_kept,    // the machine wants to leave the bus, and the host does not say yes
  adapter_kept,   // the host keeps an adapter's memory for good
  device_failed,  // guest::trouble alone: a device's own work, or its stop, ended with a failure
  program_failed, // guest::trouble alone: the program did, after the host's wish was granted
  // Why there is no network (kept_adapter::why_gone); these are not thrown.
  no_adapter,
  adapter_gone,
  adapter_unplugged,
};

constexpr const char* describe(guest_error code) noexcept {
  switch (code) {
  case guest_error::no_controller:
    return "the host offers no disk controller";
  case guest_error::no_clock:
    return "the host offers no time";
  case guest_error::no_memory:
    return "there is no memory to share with the host";
  case guest_error::bus_silent:
    return "the host did not answer in time";
  case guest_error::controller_silent:
    return "the disk controller did not answer in time";
  case guest_error::disk_silent:
    return "the disk did not answer in time";
  case guest_error::adapter_silent:
    return "the network adapter did not answer in time";
  case guest_error::clock_silent:
    return "the host's clock did not answer in time";
  case guest_error::memory_kept:
    return "the host does not say that it is done with this machine and its memory; if that "
           "lasts, only a restart of the machine helps";
  case guest_error::adapter_kept:
    return "the host does not give the network adapter's memory back";
  case guest_error::device_failed:
    return "a device's work beside the program failed";
  case guest_error::program_failed:
    return "the program failed as the machine was told to go";
  case guest_error::no_adapter:
    return "the host offers no network adapter";
  case guest_error::adapter_gone:
    return "the network adapter was taken away";
  case guest_error::adapter_unplugged:
    return "the network adapter is not connected to a switch";
  }
  return "Hyper-V guest: unknown error";
}

inline constexpr error_domain guest_errors{"hyperv guest", [](std::uint16_t detail) noexcept {
                                             return describe(static_cast<guest_error>(detail));
                                           }};
constexpr const error_domain& domain_of(guest_error) noexcept { return guest_errors; }
constexpr errc to_errc(guest_error code) noexcept {
  switch (code) {
  case guest_error::no_controller:
  case guest_error::no_clock:
  case guest_error::no_adapter:
  case guest_error::adapter_gone:
  case guest_error::adapter_unplugged:
    return errc::not_connected;
  case guest_error::no_memory:
    return errc::no_space;
  default:
    return errc::timed_out;
  }
}

} // namespace vtr::hyperv
