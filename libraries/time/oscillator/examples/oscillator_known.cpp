// Tests the learning on crystals whose rate is known, each a little different.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vtr/oscillator/model.hpp>

namespace oscillator = vtr::oscillator;

int main() {
  // guide: known
  double worst = 0;
  for (int i = 0; i < 100; ++i) {
    const auto rate = [&](double celsius) { // from -20 to +20 ppm, a curve about 20 to 30 C
      return (i - 49.5) * 0.4e-6 - 0.035e-6 * std::pow(celsius - 20 - i % 11, 2);
    };
    oscillator::model clock({.tempco_sigma = 1e-6, .tempco2_sigma = 1e-7, .phase_noise = 10e-6});
    double off = 0, celsius = 0;
    for (int minute = 0; minute <= 7 * 24 * 60; minute += 10) { // a week, day and night
      off += rate(celsius) * 600;
      clock.pulse(minute * 60, off, celsius);
      celsius = 17 + 6 * std::sin(minute * 6.283 / (24 * 60));
    }
    worst = std::max(worst, std::fabs(clock.frequency(7 * 86400, 5) - rate(5)));
  }
  std::puts(worst < 1e-9 ? "100 crystals: right to 0.001 ppm at 5 C" : "learned wrong");
  // guide: end
}
