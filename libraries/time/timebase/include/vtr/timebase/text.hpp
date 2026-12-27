// A moment as a date and a time of day, and as text (decision 0249); and a clock's error as
// text.
//
//   civil(utc, minutes_east)               year, month, day, hour, minute, second
//   format(utc, {.digits, .minutes_east})  a text such as 19:03:02.125+01:00 after its date
//   format_tai(moment, {.digits})          the same for a moment on the TAI scale
//   format(offset)                         "1.250 s behind", "40.000 ms ahead"
//
// The inserted second is 23:59:60, and 00:59:60 an hour to the east. Digits are cut off
// and not rounded, as a clock's display does it: a text never names a second that has not
// begun. A time zone's rules (daylight saving) are not here; `minutes_east` is what holds
// at the moment, which the program knows.
//
// The text is in the returned object; nothing allocates.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <vtr/core/panic.hpp>
#include <vtr/time/text.hpp>
#include <vtr/time/time.hpp>
#include <vtr/timebase/instant.hpp>
#include <vtr/timebase/timescale.hpp>
#include <vtr/timebase/units.hpp>
#include <vtr/wide/wide.hpp>

namespace vtr::timebase {

// What a wall clock and a calendar show.
struct civil_time {
  std::int64_t year;
  unsigned month;  // 1 to 12
  unsigned day;    // 1 to 31
  unsigned hour;   // 0 to 23
  unsigned minute; // 0 to 59
  unsigned second; // 0 to 59, and 60 in an inserted second
  friend constexpr bool operator==(const civil_time&, const civil_time&) noexcept = default;
};

// The date and the time of day of `utc`, `minutes_east` minutes ahead of it (60 for Berlin
// in winter, -300 for New York). Offsets are less than a day; another panics.
[[nodiscard]] constexpr civil_time civil(const utc_time& utc, int minutes_east = 0) noexcept {
  VTR_ASSERT(minutes_east > -1440 && minutes_east < 1440);
  std::int64_t days = utc.posix / 86400;
  std::int64_t of_day = utc.posix % 86400 + minutes_east * 60; // less than two days
  while (of_day < 0) {
    of_day += 86400;
    --days;
  }
  while (of_day >= 86400) {
    of_day -= 86400;
    ++days;
  }
  const civil_date date = civil_from_days(days);
  const auto left = static_cast<unsigned>(of_day);
  return {date.year,   date.month,     date.day,
          left / 3600, left / 60 % 60, left % 60 + (utc.leap ? 1u : 0u)};
}

// How format() writes a moment.
struct text_format {
  unsigned digits = 0;  // of a second's fraction, 0 to 18
  int minutes_east = 0; // as civil()'s; with one the text ends in +01:00
};

// The text of one moment, with its length. It holds the longest that format() writes.
class moment_text {
public:
  [[nodiscard]] constexpr const char* c_str() const noexcept { return text_.data(); }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {text_.data(), size_}; }

private:
  friend constexpr moment_text format(const utc_time& utc, const text_format& how) noexcept;
  constexpr void put(char c) noexcept { text_[size_++] = c; }
  // `v` with at least `width` digits.
  constexpr void number(std::uint64_t v, unsigned width) noexcept {
    std::array<char, 20> back{};
    unsigned n = 0;
    for (; v != 0 || n < width; v /= 10)
      back[n++] = static_cast<char>('0' + v % 10);
    while (n != 0)
      put(back[--n]);
  }

  // A sign, 12 digits of a year, "-12-24 19:03:02", a point, 18 digits, "+01:00", a zero.
  std::array<char, 1 + 12 + 15 + 1 + 18 + 6 + 1> text_{};
  std::size_t size_ = 0;
};

// `utc` as text, a date and a time that sort as they read. More than 18 digits, or an
// offset of a day, panics.
[[nodiscard]] constexpr moment_text format(const utc_time& utc,
                                           const text_format& how = {}) noexcept {
  VTR_ASSERT(how.digits <= 18);
  const civil_time at = civil(utc, how.minutes_east);
  moment_text out;
  if (at.year < 0)
    out.put('-');
  out.number(static_cast<std::uint64_t>(at.year < 0 ? -at.year : at.year), 4);
  out.put('-');
  out.number(at.month, 2);
  out.put('-');
  out.number(at.day, 2);
  out.put(' ');
  out.number(at.hour, 2);
  out.put(':');
  out.number(at.minute, 2);
  out.put(':');
  out.number(at.second, 2);
  if (how.digits != 0)
    out.put('.');
  // 0.4 s has no exact fraction of 2^64. The nearest is below it, and must not show 0.399.
  std::uint64_t fraction = utc.fraction + (utc.fraction != 0 && ~utc.fraction != 0 ? 1 : 0);
  for (unsigned i = 0; i < how.digits; ++i) { // ten times the fraction: a digit, and the rest
    const wide::UInt<128> ten = wide::UInt<128>(fraction) * wide::UInt<128>(10u);
    out.put(static_cast<char>('0' + (ten >> 64).low64()));
    fraction = ten.low64();
  }
  if (how.minutes_east != 0) {
    const auto off =
        static_cast<unsigned>(how.minutes_east < 0 ? -how.minutes_east : how.minutes_east);
    out.put(how.minutes_east < 0 ? '-' : '+');
    out.number(off / 60, 2);
    out.put(':');
    out.number(off % 60, 2);
  }
  return out;
}

// A moment on the TAI scale, which has no leap seconds and is ahead of UTC (by 37 s since
// 2017). For UTC ask a leap_table first.
[[nodiscard]] constexpr moment_text format_tai(instant tai, const text_format& how = {}) noexcept {
  return format(utc_time{tai.seconds(), tai.fraction(), false}, how);
}

// The text of one offset, with its length.
class offset_text {
public:
  [[nodiscard]] constexpr const char* c_str() const noexcept { return text_.data(); }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {text_.data(), size_}; }

private:
  friend constexpr offset_text format(offset off) noexcept;
  constexpr void put(std::string_view part) noexcept {
    for (const char c : part)
      text_[size_++] = c;
  }

  std::array<char, 16 + 7 + 1> text_{}; // "2562047 h 47 min", " behind", a zero
  std::size_t size_ = 0;
};

// How far a clock is from right, to put after "the clock is": time::text's words, and the
// direction. It is rounded to the last digit shown (minutes, from an hour on), and "0 ns" has no
// direction; one over 290 years is shown as that. An offset that is not finite panics.
[[nodiscard]] constexpr offset_text format(offset off) noexcept {
  VTR_ASSERT(off.finite());
  constexpr double longest = 9.2e18; // ns, which a time::duration still holds
  const double exact = off.size().ns() + 0.5;
  std::int64_t ns = static_cast<std::int64_t>(exact < longest ? exact : longest);
  constexpr std::int64_t second = 1'000'000'000;
  const std::int64_t digit = ns >= 3600 * second ? 60 * second
                             : ns >= 60 * second ? second
                             : ns >= second      ? 1'000'000
                             : ns >= 1'000'000   ? 1'000
                                                 : 1;
  ns += digit / 2;
  ns -= ns % digit;
  offset_text out;
  out.put(time::text(time::nanoseconds(ns)).view());
  if (ns != 0)
    out.put(off.ahead() > s(0) ? " ahead" : " behind");
  return out;
}

} // namespace vtr::timebase
