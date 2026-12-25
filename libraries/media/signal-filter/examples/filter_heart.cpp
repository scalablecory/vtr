// A heartbeat, 500 samples a second, through the hum of the mains: 50 Hz, then 60 Hz after
// a journey. The filter is changed while it runs.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vtr/filter_design/named.hpp>
#include <vtr/signal_filter/chain.hpp>

namespace design = vtr::filter_design;

int main() {
  const double rate = 500;
  const auto europe = design::notch(rate, {.hz = 50, .q = 5});
  const auto america = design::notch(rate, {.hz = 60, .q = 5});
  if (!europe || !america)
    return 1;

  // guide: change
  vtr::signal_filter::chain<1> clean{*europe};
  double worst = 0;
  for (int i = 0; i < 4000; ++i) {
    const double t = i / rate, hum = i < 2000 ? 50 : 60;
    if (i == 2000 && !clean.change({*america}))
      return 1;
    const double heart = std::exp(-200 * std::pow(std::fmod(t, 0.8) - 0.2, 2));
    const double shown = clean(heart + 0.5 * std::sin(6.283185307179586 * hum * t));
    if (i % 2000 > 500) // after the filter has settled
      worst = std::max(worst, std::fabs(shown - heart));
  }
  // guide: end
  std::printf("off by %.2f at most\n", worst);
}
