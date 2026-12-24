// The firmware's real-time clock (UEFI 2.10 8.3, Time Services): EFI_TIME, GetTime through
// the runtime services table, and a reading as UTC seconds since 1970, or why there is none
// (`rtc_absent`, an outcome: a machine may have no clock, or one that fails). GetTime may be
// called before ExitBootServices, and after it only where the platform keeps the runtime
// services mapped (x86_64-uefi does; aarch64-uefi does not).
//
// The time zone is ignored, as Linux's rtc-efi driver ignores it: OVMF and AAVMF report
// EFI_UNSPECIFIED_TIMEZONE with QEMU's RTC in UTC (QEMU's `-rtc base=utc`, its default). A
// firmware keeping local time gives a reading off by its zone; its user (the NTP service's
// seed) corrects that at the first step. The nanoseconds are dropped: the clocks QEMU's
// firmware reads count whole seconds.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/timebase/instant.hpp>
#include <vtr/uefi/uefi.hpp>

namespace vtr::uefi {

// EFI_TIME (UEFI 2.10 8.3.1). The ranges are the ones unix_seconds accepts.
struct time {
  std::uint16_t year = 0;  // 1900 to 9999
  std::uint8_t month = 0;  // 1 to 12
  std::uint8_t day = 0;    // 1 to the month's last
  std::uint8_t hour = 0;   // 0 to 23
  std::uint8_t minute = 0; // 0 to 59
  std::uint8_t second = 0; // 0 to 59
  std::uint8_t pad1 = 0;
  std::uint32_t nanosecond = 0; // 0 to 999,999,999
  std::int16_t time_zone = 0;   // minutes from UTC, or unspecified_time_zone (ignored)
  std::uint8_t daylight = 0;    // EFI_TIME_ADJUST_DAYLIGHT, EFI_TIME_IN_DAYLIGHT (ignored)
  std::uint8_t pad2 = 0;
};
static_assert(sizeof(time) == 16);
inline constexpr std::int16_t unspecified_time_zone = 2047;
inline constexpr status unsupported = error_bit | 3;
// GetTime's slot in the runtime services table (UEFI 2.10 4.5).
inline constexpr int get_time_i = 0;

// Why there is no time from the real-time clock.
enum class rtc_absent : std::uint8_t {
  no_clock,     // the firmware has none (EFI_UNSUPPORTED), or the platform found none
  device_error, // GetTime failed otherwise, or the clock could not be mapped
  invalid_time, // a field out of its range (a clock never set, or a corrupt one)
};

// `why` in words for the person who runs the program, as the event log shows it.
[[nodiscard]] constexpr const char* describe(rtc_absent why) noexcept {
  switch (why) {
  case rtc_absent::no_clock:
    return "no real-time clock";
  case rtc_absent::device_error:
    return "the real-time clock failed";
  case rtc_absent::invalid_time:
    return "the real-time clock's time is not a date";
  }
  return "unknown error";
}

// `when` as UTC seconds since 1970 (the time zone, daylight flags and nanoseconds ignored:
// the header comment), or invalid_time when a field is out of its range.
[[nodiscard]] constexpr std::expected<std::int64_t, rtc_absent>
unix_seconds(const time& when) noexcept {
  const time& t = when;
  if (t.year < 1900 || t.year > 9999 || t.month < 1 || t.month > 12 || t.day < 1 || t.hour > 23 ||
      t.minute > 59 || t.second > 59 || t.nanosecond > 999'999'999)
    return std::unexpected(rtc_absent::invalid_time);
  const std::int64_t first = timebase::days_from_civil(t.year, t.month, 1);
  const std::int64_t next = t.month == 12 ? timebase::days_from_civil(t.year + 1, 1, 1)
                                          : timebase::days_from_civil(t.year, t.month + 1u, 1);
  if (t.day > next - first)
    return std::unexpected(rtc_absent::invalid_time);
  const std::int64_t days = first + t.day - 1;
  return ((days * 24 + t.hour) * 60 + t.minute) * 60 + t.second;
}

// The clock now, through GetTime in `rt` (the header comment says when it may be called).
inline std::expected<std::int64_t, rtc_absent> read_rtc(runtime_services& rt) noexcept {
  using get_time_fn = status VTR_EFIAPI (*)(time*, void*);
  time now{};
  const status s = reinterpret_cast<get_time_fn>(rt.fn[get_time_i])(&now, nullptr);
  if (s == unsupported)
    return std::unexpected(rtc_absent::no_clock);
  if (s != success)
    return std::unexpected(rtc_absent::device_error);
  return unix_seconds(now);
}

} // namespace vtr::uefi
