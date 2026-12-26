// The UEFI host's boot steps for the event log's boot timeline (host_log.hpp, with
// web::zoned_display): when the platform was ready and when the NIC came up, read before the
// logger exists. An image with the event log (vtr_app's EVENT_LOG, which defines
// VTR_WEB_HOST_EVENT_LOG) notes the NIC in uefi.hpp's start (note_nic); the event log's part
// reads both when it is built and records them at those instants (log::logger::aside_at). An
// image without the event log neither calls nor names them.
#pragma once

#include <cstdint>
#include <optional>
#include <type_traits>
#include <vtr/platform/platform.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/machine.hpp>

namespace vtr::web::uefi_host {

// The NIC's bring-up, as uefi.hpp's start saw it return.
struct boot_nic {
  time::instant at{}; // on the host's clock (stack_clock), when Nic::start returned
  bool known = false; // set by note_nic: the image's start noted it
  bool link_up = false;
};
// The image's one (a function-local static: an image that never notes a NIC has none).
inline boot_nic& noted_nic() noexcept {
  static boot_nic nic;
  return nic;
}
inline void note_nic(time::instant at, bool link_up) noexcept {
  noted_nic() = boot_nic{.at = at, .known = true, .link_up = link_up};
}

// When the platform finished its setup (the memory map taken, the "boot:" line's total), on
// the host's clock: the platform's stage counter converted as its clock converts it. None
// where the host's clock is not the platform's (decision 0208's found machine, whose clock
// may be Hyper-V's reference clock).
inline std::optional<time::instant> platform_ready() noexcept {
  if constexpr (!std::is_same_v<machine_clock, platform::clock>) {
    return std::nullopt;
  } else {
#if defined(__x86_64__)
    return time::instant{static_cast<std::int64_t>(x86_64::tsc_to_ns(platform::info().tsc_ready))};
#elif defined(__aarch64__)
    return time::instant{
        static_cast<std::int64_t>(aarch64::counter_to_ns(platform::info().counter_ready))};
#else
    return std::nullopt;
#endif
  }
}

} // namespace vtr::web::uefi_host
