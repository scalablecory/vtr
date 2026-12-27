// The dates of files: how a drive says one, and where it takes today's from.
#pragma once

#include <concepts>
#include <cstdint>
#include <vtr/timebase/instant.hpp>

namespace vtr::drive {

// A date and a time of day as a card has them, which does not say where on earth. A card counts
// from 1980 in steps of two seconds; a program without a clock gives every file 1980-01-01.
struct date_time {
  int year = 1980;
  unsigned month = 1, day = 1; // from 1 on; 0 where a card has none
  unsigned hour = 0, minute = 0, second = 0;
  friend constexpr bool operator==(const date_time&, const date_time&) noexcept = default;
};

// The time of day: any object with `unix_ms()`, the milliseconds since 1970 (UTC).
template <class C>
concept clock = requires(C& of) {
  { of.unix_ms() } -> std::convertible_to<std::uint64_t>;
};

// For a drive without one.
struct no_clock {};

namespace detail {

constexpr date_time date_at(std::uint64_t unix_ms, int minutes_east) noexcept {
  const auto seconds = static_cast<std::int64_t>(unix_ms / 1000) + std::int64_t{minutes_east} * 60;
  const std::int64_t of_day = (seconds % 86400 + 86400) % 86400;
  const auto day = timebase::civil_from_days((seconds - of_day) / 86400);
  const auto left = static_cast<unsigned>(of_day);
  return {.year = static_cast<int>(day.year),
          .month = day.month,
          .day = day.day,
          .hour = left / 3600,
          .minute = left / 60 % 60,
          .second = left % 60};
}

// As FAT and exFAT write one: year - 1980 << 25 | month << 21 | day << 16 | hour << 11 |
// minute << 5 | second / 2.
constexpr date_time date_of(std::uint32_t written) noexcept {
  return {.year = 1980 + static_cast<int>(written >> 25),
          .month = written >> 21 & 15,
          .day = written >> 16 & 31,
          .hour = written >> 11 & 31,
          .minute = written >> 5 & 63,
          .second = (written & 31) * 2};
}

// What a drive keeps of its clock.
template <class Clock>
struct dated_by {
  Clock* clock;
  std::int16_t minutes_east;
  // Tells a volume the time. A clock that was never set is before 1980: that changes nothing.
  void tell(auto& volume) const noexcept {
    const date_time now = date_at(clock->unix_ms(), minutes_east);
    (void)volume.set_time({.year = now.year,
                           .month = now.month,
                           .day = now.day,
                           .hour = now.hour,
                           .minute = now.minute,
                           .second = now.second});
  }
};
template <>
struct dated_by<no_clock> {
  void tell(auto& /*volume*/) const noexcept {}
};

} // namespace detail

} // namespace vtr::drive
