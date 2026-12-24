// Takes 300 ms off a clock that is ahead, without a second that comes twice.
#include <cstdio>
#include <vtr/timebase/clock_map.hpp>

namespace timebase = vtr::timebase;

int main() {
  // guide: slew
  const auto now = timebase::instant::from_seconds(1'700'000'000);
  const auto too_much = timebase::duration::nanoseconds(300'000'000);
  const timebase::slew right(now, -too_much, timebase::ppb(500'000)); // 0.5 ms a second

  for (int minute = 0; minute <= 12; minute += 3) {
    const auto shown = now + timebase::duration::seconds(minute * 60);
    std::printf("%2d min: %+.3f s\n", minute, (right.apply(shown) - shown).seconds_double());
  }
  std::printf("done after %.0f s\n", (right.end() - now).seconds_double());
  // guide: end
}
