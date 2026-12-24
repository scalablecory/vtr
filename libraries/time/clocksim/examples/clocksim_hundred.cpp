// Tests a loop on a hundred clocks instead of one, and shows two ways to fool oneself.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/servo/pi.hpp>

namespace clocksim = vtr::clocksim;
namespace servo = vtr::servo;

namespace {
// guide: loss
// How far off a clock is after four hours with GPS and three without.
double after_loss(std::uint64_t seed) {
  clocksim::oscillator clock({.y0 = 2e-8, .noise = {.q1 = 1e-20, .q2 = 1e-22}}, seed);
  clocksim::gnss_receiver gps({}, seed + 1000);
  gps.add_outage(4 * 3600, 7 * 3600);
  servo::pi_controller loop(servo::pi_gains::from_time_constant(600), -1e-6, 1e-6, 1);
  for (std::int64_t second = 0; second < 7 * 3600; ++second) {
    if (const auto pulse = gps.pps(second); pulse.valid)
      loop.update(-(clock.phase() + pulse.error), 1);
    clock.step(1, 25, 0, loop.output());
  }
  return std::fabs(clock.phase());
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
              off[49] * 1e6, off[89] * 1e6, off[99] * 1e6);
  // guide: end

  // guide: fooled
  std::printf("the same seed twice: %s\n",
              after_loss(1) == after_loss(1) ? "the same" : "different");

  clocksim::gnss_receiver gps({}, 1);
  for (int hour = 0; hour < 10; ++hour)
    gps.add_outage(hour * 3600, hour * 3600 + 60); // ten outages of a minute
  int missing = 0;
  for (std::int64_t second = 0; second < 36000; ++second)
    missing += gps.pps(second).valid ? 0 : 1;
  std::printf("pulses missing in ten outages of 60 s: %d\n", missing);
  // guide: end
}
