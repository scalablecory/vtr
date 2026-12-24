// Two ways to throw out too much, and a test that counts what is caught and what is not.
#include <array>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vtr/robust/rolling.hpp>

namespace robust = vtr::robust;

namespace {
struct filter {
  std::array<std::int64_t, 31> by_time, by_size;
  std::array<std::uint64_t, 31> scratch;
  robust::rolling_window last{by_time, by_size, scratch};
};
} // namespace

int main() {
  // guide: moved
  // The freezer is set from -18.00 C to -22.00 C, and stays there for 16 hours.
  const robust::hampel odd(15, 1);
  filter all, accepted;
  int refused_all = 0, refused_accepted = 0;
  for (int minute = 0; minute < 1000; ++minute) {
    const std::int64_t reading = (minute < 40 ? -1800 : -2200) + minute % 9;
    refused_all += odd.outlier(all.last, reading);
    all.last.push(reading); // as in the first program

    if (odd.outlier(accepted.last, reading))
      ++refused_accepted;
    else
      accepted.last.push(reading); // looks tidier, and is wrong
  }
  std::printf("window of all readings:      %3d refused\n", refused_all);
  std::printf("window of the accepted ones: %3d refused\n", refused_accepted);
  // guide: end

  // guide: still
  // A thermometer with steps of 0.10 C shows -18.00 C for half an hour, and then -17.80 C.
  filter still;
  for (int minute = 0; minute < 31; ++minute)
    still.last.push(-1800);
  const robust::hampel in_steps(15, 1, 4 * 10); // 4 times the step of the readings
  std::printf("two steps after a still half hour: %s, or %s when told of the steps\n",
              odd.outlier(still.last, -1780) ? "refused" : "accepted",
              in_steps.outlier(still.last, -1780) ? "refused" : "accepted");
  // guide: end

  // guide: count
  std::mt19937 random(1);
  int caught = 0, false_alarms = 0, early = 0;
  for (int sensor = 0; sensor < 100; ++sensor) { // each has one wrong reading in 1000
    filter f;
    const int wrong = 100 + int(random() % 900);
    for (int minute = 0; minute < 1000; ++minute) {
      const std::int64_t good = -1800 + int(random() % 41) - 20; // 0.20 C to each side
      const std::int64_t reading = minute == wrong ? 8500 : good;
      if (odd.outlier(f.last, reading)) {
        caught += minute == wrong;
        false_alarms += minute != wrong;
        early += minute != wrong && !f.last.full();
      }
      f.last.push(reading);
    }
  }
  std::printf("%d of 100 wrong readings caught\n", caught);
  std::printf("%d of 99900 good ones refused, %d of them in the first half hour\n", false_alarms,
              early);
  // guide: end
}
