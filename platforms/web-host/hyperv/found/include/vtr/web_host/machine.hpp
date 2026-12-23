// The clock of an image that finds out at boot where it runs (decision 0208), in place of the
// UEFI host's own file of this name: Hyper-V's reference clock when the hypervisor offers every
// part the image needs of it (hyperv_core), else the platform's. The choice is made once, by
// the machine_clock the host builds before its executor, and the console says which, and what
// was missing. Everything reads the chosen clock through one clock_ref, as it would the only
// one.
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web::uefi_host {

// What the image takes from the hypervisor, all of it or none: hypercalls, the clock, the
// interrupt controller and the timer. VMBus stands on it.
struct hyperv_core {
  // Throws: `invalid_argument`, which names what the hypervisor does not offer, and
  // `io_failure` for a hypercall page it refuses. What was enabled before is disabled again.
  explicit hyperv_core(const hyperv::features& offered);

  hyperv::hypercall_page calls;
  hyperv::reference_clock clock;
  std::uint32_t vp; // the boot core's index
  hyperv::synic synic;
  hyperv::idle_source idle;
};

// The one the image runs on; null when it runs on the CPU's clock and timer. After the
// machine_clock.
hyperv_core* on_hyperv() noexcept;

// Makes the choice, says it, and returns the clock's reference; both live as the image.
// Panics when Hyper-V's parts are not all there and the CPU has no timer the image can use
// instead. Called once, by machine_clock.
time::clock_ref choose_clock() noexcept;

// The chosen clock, as the UEFI host's machine names it.
struct machine_clock : time::clock_ref {
  machine_clock() noexcept : clock_ref(choose_clock()) {}
};
inline time::clock_ref clock_of(const machine_clock& clock) noexcept { return clock; }

// The time now, in UTC seconds since 1970, that web::ntp starts from: on Hyper-V from the time
// the host gave when the network device was looked for, and none if it gave none
// (hyperv_time.hpp); else the RTC's. Or why there is none (static text).
std::expected<std::int64_t, std::string_view> time_at_boot() noexcept;
// Its name in the event log, for a machine that has been found.
struct time_source {
  static std::string_view name() noexcept {
    return on_hyperv() != nullptr ? "the host" : "the RTC";
  }
};

} // namespace vtr::web::uefi_host
