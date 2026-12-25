// Shows one moment on the wall in Greenwich and in Berlin, and a moment that a timer caught, to
// the nanosecond.
#include <cstdio>
#include <vtr/timebase/clock_map.hpp>
#include <vtr/timebase/text.hpp>
#include <vtr/timebase/timescale.hpp>

namespace timebase = vtr::timebase;

int main() {
  const auto leaps = timebase::leap_table::builtin();
  const auto moment = timebase::from_gnss(timebase::gps, {2450, 389'000, 0});
  const auto utc = leaps.to_utc(moment);
  if (!utc) {
    std::puts(describe(utc.error()));
    return 1;
  }

  // guide: wall
  std::puts(timebase::format(*utc).c_str());
  std::puts(timebase::format(*utc, {.digits = 3, .minutes_east = 60}).c_str()); // Berlin, winter

  const auto berlin = timebase::civil(*utc, 60);
  std::printf("it is %02u:%02u on %u.%u.\n", berlin.hour, berlin.minute, berlin.day, berlin.month);

  // A timer of 48 MHz read zero at that moment, and 1,000,001 when something happened.
  const timebase::counter_map timer(0, moment, timebase::period_from_hz(48'000'000));
  std::puts(timebase::format(*leaps.to_utc(timer.apply(1'000'001)), {.digits = 9}).c_str());
  // guide: end
}
