// Tests a loop on a hundred clocks instead of one, and shows two ways to fool oneself.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/servo/clock_steering.hpp>

namespace clocksim = vtr::clocksim;
namespace servo = vtr::servo;
namespace timebase = vtr::timebase;

namespace {
// guide: loss
// How far off a clock is, in microseconds, after four hours with GPS and three without.
double after_loss(std::uint64_t seed) {
  clocksim::oscillator clock(clocksim::quartz::tcxo, seed);
  clocksim::gnss_receiver gps({}, seed + 1000);
  if (!gps.add_outage({.from = timebase::s(4 * 3600), .lasting = timebase::s(3 * 3600)}))
    std::abort(); // no outage, no test
  servo::clock_steering loop(
      {.time_constant = timebase::s(600), .at_most = timebase::per_million(5)});
  for (std::int64_t second = 0; second < 7 * 3600; ++second) {
    if (const auto pulse = gps.pps(second); pulse.valid)
      loop.update(clock.offset() + ahead(timebase::s(pulse.error)), timebase::s(1));
    clock.step(timebase::s(1), {.steered = loop.steered()});
  }
  return clock.offset().size().us();
}
// guide: end
} // namespace

int main() {
  // guide: hundred
  std::array<double, 100> off;
  for (std::uint64_t seed = 0; seed < off.size(); ++seed)
    off[seed] = after_loss(seed);
  std::sort(off.begin(), off.end());
  std::printf("three hours alone: half are within %.1f us, 90 of 100 within %.1f us, the worst is "
              "%.1f us off\n",
              off[49], off[89], off[99]);
  // guide: end

  // guide: fooled
  std::printf("the same seed twice: %s\n",
              after_loss(1) == after_loss(1) ? "the same" : "different");

  clocksim::gnss_receiver gps({}, 1);
  for (int hour = 0; hour < 10; ++hour) // ten outages of a minute
    if (!gps.add_outage({.from = timebase::s(hour * 3600), .lasting = timebase::s(60)}))
      std::printf("the outage of hour %d was refused\n", hour);
  // guide: end
}
