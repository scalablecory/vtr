// Turns what a timer caught into times: over its wraps, over an hour without a pulse, and over a
// pulse that came with the wrong second.
#include <cstdint>
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/pps.hpp>

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;

int main() {
  clocksim::oscillator quartz({.y0 = 3e-6}, 1); // it gains 3 us each second

  // guide: timer
  // A 32-bit timer at 240 MHz: it starts again at 0 every 18 seconds.
  gpsdo::pps_phase<32> times({.capture_hz = 240'000'000});

  for (std::int64_t second = 0; second <= 3700; ++second) {
    const auto caught = clocksim::capture_count(double(second), quartz.phase(), 240e6, 32);
    quartz.step(1);
    if (second > 60 && second < 3660)
      continue;                                                // an hour without a pulse
    const std::int64_t label = second == 3680 ? 3681 : second; // the receiver miscounts, once

    const auto seen = times.add(caught, label, 0.0); // 0.0: no correction from the receiver
    if (!seen.valid)
      std::printf("second %4lld: timer at %10llu, refused\n", static_cast<long long>(label),
                  static_cast<unsigned long long>(caught));
    else if (second % 3660 == 0 || second == 60 || second == 3700)
      std::printf("second %4lld: timer at %10llu, ahead by %8.2f us\n",
                  static_cast<long long>(label), static_cast<unsigned long long>(caught),
                  seen.phase * 1e6);
  }
  // guide: end
}
