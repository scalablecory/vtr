// Puts a clock right without a jump: it runs a little faster or slower until it agrees.
#include <cstdio>
#include <vtr/servo/pi.hpp>

namespace servo = vtr::servo;

int main() {
  double off = -0.040;            // the clock is 40 ms behind
  const double own_rate = -20e-6; // and loses 20 us more each second

  // A time constant of 30 seconds, and 500 parts in a million of steering at most.
  servo::pi_controller steer(servo::pi_gains::from_time_constant(30), -500e-6, 500e-6, 1);

  std::puts("second   off by      its rate is changed by");
  for (int second = 0; second <= 300; ++second) {
    const double change = steer.update(0 - off, 1.0); // wanted minus measured, each second
    if (second % 60 == 0)
      std::printf("%4d   %+8.3f ms   %+7.1f ppm\n", second, off * 1e3, change * 1e6);
    off += own_rate + change; // what the clock does in this second
  }
}
