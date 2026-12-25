// Tests the learning on crystals whose rate is known, each a little different.
#include <cmath>
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/oscillator/crystal.hpp>

using namespace vtr;

int main() {
  // guide: known
  clocksim::normal_source noise(1);
  int within = 0;
  for (int i = 0; i < 1000; ++i) {
    const auto rate = [&](double celsius) { // from -20 to +20 ppm, a curve about 20 to 30 C
      return (i - 499.5) * 0.04e-6 - 0.035e-6 * std::pow(celsius - 20 - i % 11, 2);
    };
    oscillator::crystal clock({.kind = oscillator::watch_crystal, .compared_to = timebase::ms(1)});
    double off = 0, celsius = 17;
    for (int minute = 0; minute <= 7 * 24 * 60; minute += 10) { // a week, day and night
      clock.compare({.at = timebase::s(minute * 60),
                     .offset = timebase::ahead(timebase::s(off) + timebase::ms(noise.normal())),
                     .celsius = celsius});
      celsius = 17 + 6 * std::sin(minute * 6.283 / (24 * 60));
      off += rate(celsius) * 600;
    }
    const auto cold = clock.predict(timebase::s(7 * 86'400), 5);
    within += std::fabs(cold.rate.fast().fraction() - rate(5)) <= cold.within.fraction();
  }
  std::printf("%d of 1000 crystals ran at 5 C as it said\n", within);
  // guide: end
}
