// Tests conversions of time while the program compiles, and around each leap second.
#include <cstdio>
#include <vtr/timebase/timescale.hpp>

namespace timebase = vtr::timebase;

// guide: check
// From one New Year to the next: 2016 had 366 days, and a second more.
constexpr auto leaps = timebase::leap_table::builtin();
constexpr auto new_year(int year) {
  return *leaps.to_tai({timebase::days_from_civil(year, 1, 1) * 86400});
}
static_assert(new_year(2017) - new_year(2016) == timebase::duration::seconds(366 * 86400 + 1));

int main() {
  int right = 0, wrong = 0;
  for (std::size_t i = 1; i < leaps.size(); ++i) // there and back, two seconds to each side
    for (int second = -2; second <= 2; ++second) {
      const auto t =
          timebase::instant::from_seconds(leaps[i].posix + leaps[i].tai_minus_utc + second);
      const auto utc = leaps.to_utc(t);
      ++(utc && leaps.to_tai(*utc) == t ? right : wrong);
    }
  std::printf("%d right, %d wrong\n", right, wrong);
}
// guide: end
