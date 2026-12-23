// Seeding the NTP service's clock from the host's real-time clock (decision 0108 items 10
// and 24, amendment A4): a host with one (the UEFI hosts: the firmware's; the simulated
// host: one its environment configures) starts `web::wall_clock` at the RTC's time, so the
// clock gives that time at once (quality `rtc`, not synchronized: no Date) and the first
// NTP adjustment is the RTC's error, not the time since the leap table's last change. A
// reading that fails or is implausible leaves the clock without a time until NTP's, as a
// value: the outcome goes to the event log (report_seed: host_events::ntp_rtc_time and
// ntp_seeded), not a throw.
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>

namespace vtr::web_host {

// What seeding came to.
struct rtc_seed {
  // Seeded; no reading (`why`); a reading the clock refused (`unix_s`).
  enum class outcome : std::uint8_t { seeded, unreadable, implausible };
  outcome what = outcome::unreadable;
  std::int64_t unix_s = 0; // the reading, UTC seconds since 1970: seeded, implausible
  std::string_view why{};  // unreadable: the host's reason (static text)
};

// Seeds `clock` (a web::wall_clock) from `reading`: the RTC's time as UTC seconds since
// 1970, or why there is none.
template <class Clock>
rtc_seed seed_clock(Clock& clock, std::expected<std::int64_t, std::string_view> reading) noexcept {
  if (!reading)
    return {.what = rtc_seed::outcome::unreadable, .why = reading.error()};
  const bool taken = clock.seed(*reading);
  return {.what = taken ? rtc_seed::outcome::seeded : rtc_seed::outcome::implausible,
          .unix_s = *reading};
}

// Reports `seed` to `reports` (the host's reports.hpp value): when the clock took the RTC's
// time, first that time as `clock` (a web::wall_clock) gives it now, so the log's lines show
// it from here on (ntp_rtc_time), then the outcome's line (ntp_seeded).
template <class Reports, class Clock>
void report_seed(const Reports& reports, const rtc_seed& seed, const Clock& clock) noexcept {
  if (seed.what == rtc_seed::outcome::seeded)
    if (const auto time = clock.now())
      reports.ntp_rtc_time(time->unix_ns);
  reports.ntp_seeded(seed);
}

// The time before NTP's always comes from the RTC, and the event log's texts say so. A host
// where it may come from elsewhere names a type with
//   static std::string_view name() noexcept    "the RTC", or what stands in its place
// instead (host_events' `Source`).
struct always_rtc {};

// Nothing kept: a host part without the event log holds no seed outcome.
struct no_rtc_seed {};

} // namespace vtr::web_host
