// Seeding the NTP service's clock from the host's real-time clock (decision 0108 items 10
// and 24): a host with one (the UEFI hosts: the firmware's; the simulated host: one its
// environment configures) starts `web::wall_clock` at the RTC's time, so the first NTP
// adjustment is the RTC's error, not the time since the leap table's last change. The
// clock stays unset until NTP sets it (wall_clock::seed): an RTC is not a time source the
// host trusts. A reading that fails or is implausible leaves the clock unseeded, as a
// value: the outcome goes to the event log (host_events::ntp_seeded), not a throw.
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

// Nothing kept: a host part without the event log holds no seed outcome.
struct no_rtc_seed {};

} // namespace vtr::web_host
