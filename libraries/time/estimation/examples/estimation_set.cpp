// How far off a computer's clock is, from readings over a network that are off by 5 ms
// themselves. At minute 100 somebody sets the clock a second ahead.
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/estimation/clock_filter.hpp>

using namespace vtr;

int main() {
  estimation::clock_filter clock({.kind = estimation::plain_crystal,
                                  .offset_within = timebase::s(1),
                                  .rate_within = timebase::per_million(100)});

  clocksim::oscillator real(clocksim::quartz::plain_crystal, 1); // made up, so we know the truth
  clocksim::normal_source noise(3);
  for (int minute = 0; minute <= 180; ++minute) {
    const auto truth = real.offset() + timebase::ahead(timebase::s(minute < 100 ? 0 : 1));
    const auto reading = truth + timebase::ahead(timebase::ms(5 * noise.normal()));

    const auto became = clock.add(reading, {.jitter = timebase::ms(5)});
    if (became == estimation::reading::started_again)
      std::printf("minute %d: the clock was set\n", minute);
    if (minute % 30 == 0)
      std::printf("minute %3d: %6.1f ms ahead, within %3.1f; in truth %6.1f\n", minute,
                  clock.now().ahead().ms(), clock.within().ms(), truth.ahead().ms());

    clock.pass(timebase::s(60));
    real.step(timebase::s(60));
  }
}
