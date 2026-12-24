// Learns how a clock's rate follows the temperature. Reads a line for each comparison with a
// better clock: seconds since the start, how far the clock was off (s), and the temperature.
#include <cstdio>
#include <vtr/oscillator/model.hpp>

namespace oscillator = vtr::oscillator;

int main() {
  oscillator::model clock;

  double now, off, celsius;
  while (std::scanf("%lf %lf %lf", &now, &off, &celsius) == 3)
    clock.pulse(now, off, celsius);

  std::puts("at       gains in a day");
  for (const int degrees : {0, 5, 10, 15, 20, 25})
    std::printf("%2d C     %+.2f s\n", degrees, clock.frequency(now, degrees) * 86400);
}
