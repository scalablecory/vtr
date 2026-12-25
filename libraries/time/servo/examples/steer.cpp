// Puts a clock right without a jump: it runs a little faster or slower until it agrees.
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/servo/clock_steering.hpp>

using namespace vtr;
using timebase::ms, timebase::per_million, timebase::s;

int main() {
  // In place of a real clock: one that loses 20 us each second and was set 40 ms too early.
  clocksim::oscillator clock(clocksim::quartz{.runs = timebase::slow(per_million(20))}, 1);
  const auto set_wrong_by = timebase::behind(ms(40));

  servo::clock_steering steer({.time_constant = s(30), .at_most = per_million(500)});

  std::puts("second   behind by    its rate is changed by");
  for (int second = 0; second <= 300; ++second) {
    const auto off = clock.offset() + set_wrong_by; // your measurement, each second
    const auto rate = steer.update(off, s(1));
    if (second % 60 == 0)
      std::printf("%4d   %+8.3f ms   %+7.1f ppm\n", second, off.behind().ms(),
                  rate.fast().per_million());
    if (steer.at_limit_for() == s(60))
      std::puts("       it has steered as hard as it may for a minute");
    clock.step(s(1), {.steered = rate}); // what the clock does in this second
  }
}
