// Standalone example: the device's time path. A GNSS receiver labels a PPS edge with a GPS
// week and time of week; the edge was captured by a 240 MHz counter. The example converts
// the label to TAI, maps a later capture count to TAI exactly, then to UTC (leap seconds)
// and a civil date, and splits the result into the generic pieces the NTP and PTP
// timestamp formats are made of (32.32 binary fixed point; nanoseconds plus 2^-16 ns).
#include <cstdio>
#include <vtr/timebase/clock_map.hpp>
#include <vtr/timebase/fixed.hpp>
#include <vtr/timebase/timescale.hpp>

using namespace vtr::timebase;

int main() {
  // GPS week 2400, time of week 345600 s (a Wednesday midnight GPS time).
  const instant edge = from_gnss(gps, gnss_week_time{2400, 345'600, 0});
  // The edge was captured at count 1'000'000; the counter runs at 240 MHz.
  const counter_map map(1'000'000, edge, period_from_hz(240'000'000));
  // A packet timestamp captured 1.5 s and 7 counts later.
  const std::int64_t count = 1'000'000 + 360'000'000 + 7;
  const instant t = map.apply(count);
  const auto back = map.inverse(t);
  std::printf("count %lld -> TAI %lld s + %llu / 2^64 -> count %lld (+%llu / 2^64)\n",
              static_cast<long long>(count), static_cast<long long>(t.seconds()),
              static_cast<unsigned long long>(t.fraction()), static_cast<long long>(back.count),
              static_cast<unsigned long long>(back.fraction));

  const leap_table leaps = leap_table::builtin();
  const auto utc = leaps.to_utc(t);
  if (!utc)
    return 1;
  const std::int64_t days = utc->posix / 86400;
  const std::int64_t sod = utc->posix % 86400;
  const civil_date date = civil_from_days(days);
  std::printf("UTC %04lld-%02u-%02u %02lld:%02lld:%02lld (TAI - UTC = %d s)\n",
              static_cast<long long>(date.year), date.month, date.day,
              static_cast<long long>(sod / 3600), static_cast<long long>(sod / 60 % 60),
              static_cast<long long>(sod % 60), leaps.offset_at(t).value_or(0));

  // The generic pieces: seconds and a 32-bit binary fraction, and seconds, nanoseconds
  // and a 16-bit sub-nanosecond fraction.
  const q64 utc_q = (q64(utc->posix) << 64) + q64(vtr::wide::UInt<128>(utc->fraction));
  const auto b32 = to_binary_fixed<32>(utc_q);
  const auto ns = split_decimal(t.v, 1'000'000'000, 16);
  std::printf("32.32 fraction %08llx; TAI %lld s %llu ns + %llu/65536 ns\n",
              static_cast<unsigned long long>(b32.u.low64() & 0xffffffffu),
              static_cast<long long>(ns.seconds), static_cast<unsigned long long>(ns.units),
              static_cast<unsigned long long>(ns.sub));
  // 1.5 s + 7 counts = 1.5 s + 29.1666... ns: the count maps back exactly.
  return back.count == count && back.fraction == 0 && ns.units == 500'000'029 ? 0 : 1;
}
