// When will the disk be full? Once from a week's list, and once in a program that runs all
// the time and keeps no list.
#include <cstdio>
#include <optional>
#include <vector>
#include <vtr/linalg/fit.hpp>

using namespace vtr::linalg;

struct measurement {
  double seconds; // since 1970
  double gigabytes;
};

// Stands for a clock and a disk.
std::optional<measurement> measure() {
  static const measurement all[] = {
      {1.7821e9, 402}, {1.7822e9, 406.5}, {1.7823e9, 409.5}, {1.7824e9, 414}};
  static int next = 0;
  if (next == 4)
    return std::nullopt;
  return all[next++];
}

int main() {
  // guide: list
  const std::vector<double> day{1, 2, 3, 4, 5, 6, 7};
  const std::vector<double> used{402, 405, 411, 460, 418, 420, 425}; // gigabytes
  const std::vector<double> weights{1, 1, 1, 0.01, 1, 1, 1};         // day 4: an old backup, too

  if (const auto line = fit_line(day, used, weights, {.typical_miss_below = 10}))
    std::printf("%.1f GB a day: 500 are full on day %.0f\n", line->slope(),
                (500 - line->offset()) / line->slope());
  // guide: end

  // guide: running
  line_fitter growth;
  while (const auto now = measure()) {
    growth.add(now->seconds, now->gigabytes);
    if (const auto line = growth.fit())
      std::printf("this time tomorrow: %.0f GB\n", (*line)(now->seconds + 24 * 3600));
  }
  // guide: end
}
