// What goes wrong between a receiver's time and a date: a week number that was cut off, a leap
// second that the program has not heard of, and a time too long ago.
#include <cstdint>
#include <cstdio>
#include <vtr/timebase/fixed.hpp>
#include <vtr/timebase/timescale.hpp>

namespace timebase = vtr::timebase;

namespace {
void show(const char* what, const timebase::time_result<timebase::utc_time>& utc) {
  if (!utc) {
    std::printf("%-26s %s\n", what, describe(utc.error()));
    return;
  }
  const auto date = timebase::civil_from_days(utc->posix / 86400);
  const int of_day = int(utc->posix % 86400);
  std::printf("%-26s %d-%02u-%02u %02d:%02d:%02d\n", what, int(date.year), date.month, date.day,
              of_day / 3600, of_day / 60 % 60, of_day % 60 + utc->leap);
}
} // namespace

int main() {
  auto leaps = timebase::leap_table::builtin();

  // guide: week
  // The receiver sends 10 bits of the week, so 376 comes after each 1024 weeks once more.
  show("week 376:", leaps.to_utc(timebase::from_gnss(timebase::gps, {376, 0, 0})));
  // The week in which the program was built is near enough to tell which one is meant.
  const std::int64_t week = timebase::unwrap(376, 10, 2400);
  show("week 376, near 2400:", leaps.to_utc(timebase::from_gnss(timebase::gps, {week, 0, 0})));
  // guide: end

  // guide: leap
  // Suppose that a leap second is announced for the end of 2035.
  const std::int64_t midnight = timebase::days_from_civil(2036, 1, 1) * 86400;
  const auto after_it = timebase::instant::from_seconds(midnight + 38);
  show("not told of it:", leaps.to_utc(after_it));
  if (leaps.add(midnight, 38)) // from then on, 38 seconds between the two scales
    show("told:", leaps.to_utc(after_it));
  std::printf("%-26s %s\n",
              "off by two at once:", leaps.add(midnight + 86400, 40) ? "taken" : "refused");
  // guide: end

  show("1970:", leaps.to_utc(timebase::instant::from_seconds(0)));
}
