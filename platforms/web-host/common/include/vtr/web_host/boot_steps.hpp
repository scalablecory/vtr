// The boot's steps that a host records only the first time they happen (log::cat::boot asides,
// uefi/.../host_log.hpp with web::zoned_display): the first address bound, and the clock's
// first synchronization. A lease renewed, lost and bound again, or an NTP status that stays
// synchronized, calls again and records nothing more. Common, so that it is tested hosted
// (examples/hello-web/sim/events_twin_test.cpp, over the host's events and their logger).
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/io/address.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/record.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web_host {

// Which of the steps have been recorded; each call records its step at `at` on `lg` (a
// log::logger) when it is the first that can.
class boot_steps {
public:
  // `address` the interface's IPv4 address now (unspecified when it has none): the first
  // specified one is the step "address A".
  template <class Logger>
  void address(Logger& lg, time::instant at, io::ipv4_address address) noexcept {
    if (address != io::ipv4_address{} && !std::exchange(address_, true))
      lg.template aside_at<log::level::info, log::cat::boot, "address {addr}">(at, address);
  }
  // The clock synchronized at `at`, by a server of `stratum`: the first is the step.
  template <class Logger>
  void clock(Logger& lg, time::instant at, std::uint8_t stratum) noexcept {
    if (!std::exchange(clock_, true))
      lg.template aside_at<log::level::info, log::cat::boot,
                           "clock synchronized by NTP, stratum {stratum}">(
          at, static_cast<std::uint64_t>(stratum));
  }

private:
  bool address_ = false; // the address's step recorded (set once, by address)
  bool clock_ = false;   // the clock's (set once, by clock)
};

} // namespace vtr::web_host
