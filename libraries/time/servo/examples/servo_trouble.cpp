// Runs the loop of steer.cpp into trouble, and tests it on a hundred clocks.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vtr/servo/pi.hpp>

namespace servo = vtr::servo;

namespace {
// guide: loop
// The clock, in place of the real one.
struct simulated_clock {
  double off;      // seconds
  double own_rate; // seconds a second
  double wiring = 1;
  void run(double change) { off += own_rate + wiring * change; }
};

struct outcome {
  double off;     // at the end
  double past;    // the furthest it went past zero, to the other side
  double at_most; // the part of the time in which the steering was at its limit
};

// Ten minutes of the program's loop; no measurement arrives between `lost` and `found`.
outcome steer(simulated_clock clock, int lost = 0, int found = 0) {
  servo::pi_controller steering(servo::pi_gains::from_time_constant(30), -500e-6, 500e-6, 1);
  const double side = clock.off < 0 ? -1 : 1;
  outcome seen{};
  for (int second = 0; second < 600; ++second) {
    const double off =
        second >= lost && second < found ? std::numeric_limits<double>::quiet_NaN() : clock.off;
    clock.run(steering.update(-off, 1));
    seen.past = std::max(seen.past, -side * clock.off);
    seen.at_most += std::fabs(steering.output()) == 500e-6 ? 1 / 600.0 : 0;
  }
  seen.off = clock.off;
  return seen;
}
// guide: end

void show(const char* what, const outcome& seen) {
  std::printf("%-20s off by %+9.3f ms, at its limit %3.0f%% of the time\n", what, seen.off * 1e3,
              seen.at_most * 100);
}
} // namespace

int main() {
  // guide: trouble
  show("all well:", steer({-0.040, -20e-6}));
  show("a minute unmeasured:", steer({-0.040, -20e-6}, 200, 260));
  show("never measured:", steer({-0.040, -20e-6}, 0, 600));
  show("too fast to hold:", steer({-0.040, 700e-6}));
  show("connected backwards:", steer({-0.040, -20e-6, -1}));
  // guide: end

  // guide: hundred
  double worst_off = 0, worst_past = 0;
  for (int i = 0; i < 100; ++i) {
    const auto seen = steer({(i - 49.5) * 1e-3, (i % 10 - 4.5) * 20e-6}); // 50 ms, 90 ppm
    worst_off = std::max(worst_off, std::fabs(seen.off));
    worst_past = std::max(worst_past, seen.past);
  }
  std::printf("100 clocks: at most %.3f ms off after ten minutes, %.1f ms past zero before\n",
              worst_off * 1e3, worst_past * 1e3);
  // guide: end
}
