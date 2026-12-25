// What a filter for wild readings throws out too much, and a test that counts what is caught
// and what is not.
#include <cmath>
#include <cstdio>
#include <random>
#include <vtr/robust/creep.hpp>
#include <vtr/robust/outliers.hpp>

namespace robust = vtr::robust;

int main() {
  // guide: moved
  // The freezer is set from -18 C to -22 C, and stays there for 16 hours.
  robust::outliers<31> odd({.sigmas = 10, .step = 0.01});
  int refused = 0;
  for (int minute = 0; minute < 1000; ++minute)
    refused += odd.add((minute < 40 ? -18 : -22) + 0.01 * (minute % 9));
  std::printf("after a real change: %d good readings refused\n", refused);
  // guide: end

  // guide: still
  // A thermometer with steps of 0.1 C shows -18.0 C for half an hour, and then -17.8 C.
  robust::outliers<31> wrong_step({.sigmas = 10, .step = 0.01}),
      right_step({.sigmas = 10, .step = 0.1});
  for (int minute = 0; minute < 31; ++minute)
    if (wrong_step.add(-18.0) || right_step.add(-18.0))
      std::puts("not reached");
  std::printf("two steps after a still half hour: %s, or %s when told of the steps\n",
              wrong_step.add(-17.8) ? "refused" : "accepted",
              right_step.add(-17.8) ? "refused" : "accepted");
  // guide: end

  // guide: hole
  // The meter answers "nan" each third minute, and the machine draws 12 W more from the start.
  robust::creep watch({.usual = 400, .spread = 10});
  for (int minute = 0; minute < 60; ++minute)
    if (const auto found = watch.add(minute % 3 == 2 ? NAN : 412)) {
      std::printf("minute %d: %+.0f W since %d readings ago, and %d were no number\n", minute,
                  found->by, int(found->readings_ago), int(watch.not_numbers()));
      break;
    }
  // guide: end

  // guide: count
  std::mt19937 random(1);
  int caught = 0, false_alarms = 0, early = 0;
  for (int sensor = 0; sensor < 100; ++sensor) { // each has one wrong reading in 1000
    robust::outliers<31> f({.sigmas = 10, .step = 0.01});
    const int wrong = 100 + int(random() % 900);
    for (int minute = 0; minute < 1000; ++minute) {
      const double good = -18 + 0.01 * (int(random() % 41) - 20); // 0.20 C to each side
      const bool filled = f.full();
      if (f.add(minute == wrong ? 85 : good)) {
        caught += minute == wrong;
        false_alarms += minute != wrong;
        early += minute != wrong && !filled;
      }
    }
  }
  std::printf("%d of 100 wrong readings caught\n", caught);
  std::printf("%d of 99900 good ones refused, %d of them in the first half hour\n", false_alarms,
              early);
  // guide: end
}
