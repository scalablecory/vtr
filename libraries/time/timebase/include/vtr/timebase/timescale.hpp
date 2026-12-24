// UTC with leap seconds, GPS / Galileo / BeiDou time, and the conversions between them
// and TAI device time, exact.
//
// UTC is represented as POSIX-style seconds (86400 per day since 1970-01-01) plus a
// fraction, with a flag for the inserted second 23:59:60 (which has no POSIX value of its
// own: it carries the 23:59:59 seconds value and leap = true). A negative leap second
// (none so far) skips 23:59:59.
//
// The leap table holds the TAI - UTC offset from each change on; the built-in table has
// every change from 1972-01-01 (10 s) to 2017-01-01 (37 s). Later announcements (GNSS UTC
// parameters, the IERS list) are added with add(). UTC before 1972 (when the offset was
// not an integer) is not supported.
#pragma once

#include <array>
#include <cstdint>
#include <expected>

#include <vtr/timebase/instant.hpp>

namespace vtr::timebase {

enum class time_error : std::uint8_t {
  before_1972,  // UTC before the integer-offset era
  out_of_range, // does not fit the target format
  bad_entry,    // a leap table entry that is not a +/-1 s step after the last one
  table_full,
};

// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(time_error why) noexcept {
  switch (why) {
  case time_error::before_1972:
    return "the time is before 1972, when leap seconds began";
  case time_error::out_of_range:
    return "the time is too early or too late for this format";
  case time_error::bad_entry:
    return "there is no such leap second: its time or its step is wrong";
  case time_error::table_full:
    return "there is no room for another leap second";
  }
  return "unknown error";
}

template <class T>
using time_result = std::expected<T, time_error>;

struct utc_time {
  std::int64_t posix = 0;     // seconds since 1970-01-01 00:00:00 UTC, 86400 per day
  std::uint64_t fraction = 0; // 2^-64 s
  bool leap = false;          // the inserted second 23:59:60 (posix is that of 23:59:59)
  friend constexpr bool operator==(const utc_time&, const utc_time&) noexcept = default;
};

class leap_table {
public:
  static constexpr std::size_t capacity = 64;
  struct entry {
    std::int64_t posix; // UTC midnight at which the new offset starts
    std::int32_t tai_minus_utc;
  };

  // The table through 2017-01-01 (TAI - UTC = 37 s).
  static constexpr leap_table builtin() noexcept {
    leap_table t;
    constexpr struct {
      int y;
      unsigned m;
      int off;
    } list[] = {{1972, 1, 10}, {1972, 7, 11}, {1973, 1, 12}, {1974, 1, 13}, {1975, 1, 14},
                {1976, 1, 15}, {1977, 1, 16}, {1978, 1, 17}, {1979, 1, 18}, {1980, 1, 19},
                {1981, 7, 20}, {1982, 7, 21}, {1983, 7, 22}, {1985, 7, 23}, {1988, 1, 24},
                {1990, 1, 25}, {1991, 1, 26}, {1992, 7, 27}, {1993, 7, 28}, {1994, 7, 29},
                {1996, 1, 30}, {1997, 7, 31}, {1999, 1, 32}, {2006, 1, 33}, {2009, 1, 34},
                {2012, 7, 35}, {2015, 7, 36}, {2017, 1, 37}};
    for (const auto& e : list)
      t.e_[t.n_++] = {days_from_civil(e.y, e.m, 1) * 86400, e.off};
    return t;
  }

  // Appends a change (from GNSS UTC parameters or a newer list). It must be later than
  // the last entry, at a UTC midnight, and change the offset by exactly one second.
  constexpr time_result<void> add(std::int64_t posix_midnight,
                                  std::int32_t tai_minus_utc) noexcept {
    if (n_ == capacity)
      return std::unexpected(time_error::table_full);
    if (posix_midnight % 86400 != 0 || (n_ > 0 && posix_midnight <= e_[n_ - 1].posix))
      return std::unexpected(time_error::bad_entry);
    if (n_ > 0 && tai_minus_utc != e_[n_ - 1].tai_minus_utc + 1 &&
        tai_minus_utc != e_[n_ - 1].tai_minus_utc - 1)
      return std::unexpected(time_error::bad_entry);
    e_[n_++] = {posix_midnight, tai_minus_utc};
    return {};
  }

  [[nodiscard]] constexpr std::size_t size() const noexcept { return n_; }
  [[nodiscard]] constexpr const entry& operator[](std::size_t i) const noexcept { return e_[i]; }

  // TAI - UTC in effect at a TAI instant (during an inserted second, the old offset).
  [[nodiscard]] constexpr time_result<std::int32_t> offset_at(instant t) const noexcept {
    std::int32_t off = 0;
    bool found = false;
    for (std::size_t i = 0; i < n_; ++i)
      if (t >= instant::from_seconds(e_[i].posix + e_[i].tai_minus_utc)) {
        off = e_[i].tai_minus_utc;
        found = true;
      }
    if (!found)
      return std::unexpected(time_error::before_1972);
    return off;
  }

  [[nodiscard]] constexpr time_result<utc_time> to_utc(instant t) const noexcept {
    if (n_ == 0 || t < instant::from_seconds(e_[0].posix + e_[0].tai_minus_utc))
      return std::unexpected(time_error::before_1972);
    std::size_t k = 0; // the last change at or before t
    for (std::size_t i = 0; i < n_; ++i)
      if (t >= instant::from_seconds(e_[i].posix + e_[i].tai_minus_utc))
        k = i;
    // An inserted second ending at the next change?
    if (k + 1 < n_ && e_[k + 1].tai_minus_utc == e_[k].tai_minus_utc + 1) {
      const instant start = instant::from_seconds(e_[k + 1].posix + e_[k + 1].tai_minus_utc - 1);
      if (t >= start)
        return utc_time{e_[k + 1].posix - 1, t.fraction(), true};
    }
    const instant u = t - duration::seconds(e_[k].tai_minus_utc);
    return utc_time{u.seconds(), u.fraction(), false};
  }

  [[nodiscard]] constexpr time_result<instant> to_tai(const utc_time& u) const noexcept {
    if (n_ == 0 || u.posix < e_[0].posix)
      return std::unexpected(time_error::before_1972);
    if (u.leap) {
      // 23:59:60 before the change at posix + 1.
      for (std::size_t i = 1; i < n_; ++i)
        if (e_[i].posix == u.posix + 1 && e_[i].tai_minus_utc == e_[i - 1].tai_minus_utc + 1)
          return instant::from_seconds(e_[i].posix + e_[i].tai_minus_utc - 1) +
                 duration::from_q64(q64(wide::UInt<128>(u.fraction)));
      return std::unexpected(time_error::bad_entry); // no leap second there
    }
    std::int32_t off = e_[0].tai_minus_utc;
    for (std::size_t i = 0; i < n_; ++i)
      if (u.posix >= e_[i].posix)
        off = e_[i].tai_minus_utc;
    return instant::from_seconds(u.posix + off) +
           duration::from_q64(q64(wide::UInt<128>(u.fraction)));
  }

  // +1 if a second is inserted at the end of the UTC day containing t, -1 if one is
  // deleted, else 0 (NTP's leap indicator, PTP's leap61 / leap59).
  [[nodiscard]] constexpr int pending_at(instant t) const noexcept {
    const auto u = to_utc(t);
    if (!u)
      return 0;
    // During 23:59:60 posix is that of 23:59:59, so this is still the change's midnight.
    const std::int64_t day_end = (u->posix / 86400 + 1) * 86400;
    for (std::size_t i = 1; i < n_; ++i)
      if (e_[i].posix == day_end)
        return e_[i].tai_minus_utc - e_[i - 1].tai_minus_utc;
    return 0;
  }

private:
  std::array<entry, capacity> e_{};
  std::size_t n_ = 0;
};

// GNSS system times: TAI minus a constant, counted in weeks from an epoch.
struct gnss_system {
  std::int64_t epoch_tai;      // the epoch as TAI seconds since 1970
  std::int32_t tai_minus_gnss; // seconds
};
// GPS: 1980-01-06 00:00:00 UTC = GPS time 0, TAI - GPS = 19 s.
inline constexpr gnss_system gps{days_from_civil(1980, 1, 6) * 86400 + 19, 19};
// Galileo System Time: GPS time with weeks counted from GPS week 1024 (1999-08-22 00:00:00
// GPS = 1999-08-21 23:59:47 UTC).
inline constexpr gnss_system galileo{days_from_civil(1999, 8, 22) * 86400 + 19, 19};
// BeiDou Time: 2006-01-01 00:00:00 UTC = BDT 0, TAI - BDT = 33 s.
inline constexpr gnss_system beidou{days_from_civil(2006, 1, 1) * 86400 + 33, 33};

struct gnss_week_time {
  std::int64_t week;         // full week count (not truncated)
  std::uint64_t tow_seconds; // [0, 604800)
  std::uint64_t fraction;    // 2^-64 s
  friend constexpr bool operator==(const gnss_week_time&, const gnss_week_time&) noexcept = default;
};

constexpr gnss_week_time to_gnss(const gnss_system& sys, instant t) noexcept {
  const q64 since = (t - instant::from_seconds(sys.epoch_tai)).v;
  const std::int64_t s = (since >> 64).low64();
  const std::int64_t week = (s >= 0 ? s : s - 604799) / 604800;
  return {week, static_cast<std::uint64_t>(s - week * 604800), since.u.low64()};
}

constexpr instant from_gnss(const gnss_system& sys, const gnss_week_time& w) noexcept {
  return instant::from_seconds(sys.epoch_tai + w.week * 604800 +
                               static_cast<std::int64_t>(w.tow_seconds)) +
         duration::from_q64(q64(wide::UInt<128>(w.fraction)));
}

// A truncated week number (10-bit GPS LNAV, 13-bit CNAV) is resolved with unwrap()
// (fixed.hpp) about a pivot week from a recent time or the firmware build date.

} // namespace vtr::timebase
