// Turns the time of a GPS receiver, a week and a second, into a date and a time of day.
#include <cstdint>
#include <cstdio>
#include <vtr/timebase/timescale.hpp>

namespace timebase = vtr::timebase;

int main() {
  const auto leaps = timebase::leap_table::builtin();

  for (std::uint64_t second = 15; second <= 19; ++second) {
    const auto moment = timebase::from_gnss(timebase::gps, {1930, second, 0});
    const auto utc = leaps.to_utc(moment);
    if (!utc) {
      std::puts(describe(utc.error()));
      return 1;
    }
    const auto date = timebase::civil_from_days(utc->posix / 86400);
    const int of_day = int(utc->posix % 86400);
    std::printf("GPS week 1930, second %d is %d-%02u-%02u %02d:%02d:%02d\n", int(second),
                int(date.year), date.month, date.day, of_day / 3600, of_day / 60 % 60,
                of_day % 60 + utc->leap);
  }
}
