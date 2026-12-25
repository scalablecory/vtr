// Turns the time of a GPS receiver, a week and a second, into a date and a time of day.
#include <cstdint>
#include <cstdio>
#include <vtr/timebase/text.hpp>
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
    std::printf("GPS week 1930, second %d is %s\n", int(second), timebase::format(*utc).c_str());
  }
}
