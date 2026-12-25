// Runs the loop of steer.cpp into trouble, and tests it on a hundred clocks.
#include <algorithm>
#include <cstdio>
#include <limits>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/servo/clock_steering.hpp>

using namespace vtr;
using timebase::behind, timebase::fast, timebase::slow;
using timebase::ms, timebase::per_million, timebase::s;

namespace {
// guide: loop
struct trouble {
  int from = 0, until = 0; // the seconds in which each measurement is a NaN
  bool backwards = false;  // the hardware slows down when it is told to go faster
};

struct outcome {
  timebase::offset off;             // at the end
  timebase::fine_duration past;     // the furthest that it went past right
  timebase::fine_duration at_limit; // how long it has steered as hard as it may
  int refused;                      // the measurements that were no number
};

// Ten minutes of the program's loop, with a clock that is set behind and runs at `own`.
outcome steer(timebase::offset set, timebase::rate own, trouble with = {}) {
  clocksim::oscillator clock(clocksim::quartz{.runs = own}, 1);
  servo::clock_steering steering({.time_constant = s(30), .at_most = per_million(500)});
  outcome seen{};
  for (int second = 0; second < 600; ++second) {
    seen.off = clock.offset() + set;
    seen.past = std::max(seen.past, set.behind() > s(0) ? seen.off.ahead() : seen.off.behind());
    const bool lost = second >= with.from && second < with.until;
    const auto measured = lost ? behind(s(std::numeric_limits<double>::quiet_NaN())) : seen.off;
    const auto rate = steering.update(measured, s(1));
    clock.step(s(1), {.steered = with.backwards ? slow(rate.fast()) : rate});
  }
  seen.at_limit = steering.at_limit_for();
  seen.refused = int(steering.refused());
  return seen;
}
// guide: end

void show(const char* what, const outcome& seen) {
  std::printf("%-20s off by %7.3f ms, at its limit for %3.0f s, refused %d\n", what,
              seen.off.size().ms(), seen.at_limit.seconds(), seen.refused);
}
} // namespace

int main() {
  // guide: trouble
  const auto set = behind(ms(40));
  const auto own = slow(per_million(20));
  show("all well:", steer(set, own));
  show("a minute unmeasured:", steer(set, own, {.from = 200, .until = 260}));
  show("never measured:", steer(set, own, {.until = 600}));
  show("too wrong to hold:", steer(set, fast(per_million(700))));
  show("connected backwards:", steer(set, own, {.backwards = true}));
  // guide: end

  // guide: hundred
  timebase::fine_duration off, past;
  for (int i = 0; i < 100; ++i) {
    // Up to 50 ms wrong to either side, and up to 90 ppm.
    const auto seen = steer(behind(ms(i - 49.5)), slow(per_million((i % 10 - 4.5) * 20)));
    off = std::max(off, seen.off.size());
    past = std::max(past, seen.past);
  }
  std::printf("100 clocks: at most %.3f ms off after ten minutes, %.1f ms past right before\n",
              off.ms(), past.ms());
  // guide: end
}
