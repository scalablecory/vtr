// Takes the mains hum out of a heartbeat.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/signal_filter/section.hpp>

using namespace vtr::signal_filter;

// A heart at 75 beats a minute, in millivolts, as an electrode on the skin finds it.
double heart(double t) {
  const auto wave = [t = std::fmod(t, 0.8)](double height, double at, double width) {
    return height * std::exp(-std::pow((t - at) / width, 2));
  };
  return wave(0.12, 0.15, 0.03) + wave(1, 0.32, 0.012) - wave(0.2, 0.35, 0.012) +
         wave(0.25, 0.55, 0.05);
}

int main() {
  // Takes out 50 Hz, at 500 samples a second: SciPy's iirnotch(50, 5, fs=500).
  const section_coefficients notch{0.940809, -1.522261, 0.940809, -1.522261, 0.881619};
  section_state state; // at rest

  double before = 0, after = 0; // how far the signal is from the heart, at worst
  for (int i = 0; i < 2000; ++i) {
    const double t = i / 500.0, hum = 0.5 * std::sin(2 * std::numbers::pi * 50 * t);
    const auto clean = advance(notch, state, heart(t) + hum);
    if (!clean)
      return 1;
    if (t > 0.5) { // the filter has settled
      before = std::max(before, std::fabs(hum));
      after = std::max(after, std::fabs(*clean - heart(t)));
    }
  }
  std::printf("off by up to %.2f mV before, %.2f mV after\n", before, after);
}
