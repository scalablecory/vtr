// The clock the UEFI host's machine runs on: the platform's own. An image whose clock depends
// on what it finds at boot has another file of this name, whose directory comes before this
// one's on its include path (hyperv/found/include, decision 0208). Either declares
//
//   machine_clock   default constructible, `time::instant now()`; one, which lives as the image
//   clock_of(c)     the clock_ref everything but a NIC's start reads it through
//   time_at_boot()  the time now that web::ntp starts from, or why there is none (static text)
//   time_source     where that time comes from, as the event log names it (rtc_seed.hpp)
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <vtr/platform/platform.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/rtc_seed.hpp>

namespace vtr::web::uefi_host {

using machine_clock = platform::clock;
inline time::clock_ref clock_of(machine_clock& clock) noexcept { return time::clock_ref(clock); }

// The firmware's RTC, in UTC seconds since 1970.
inline std::expected<std::int64_t, std::string_view> time_at_boot() noexcept {
  const auto read = platform::rtc_seconds();
  return read ? std::expected<std::int64_t, std::string_view>(*read)
              : std::unexpected(uefi::describe(read.error()));
}
using time_source = web_host::always_rtc;

} // namespace vtr::web::uefi_host
