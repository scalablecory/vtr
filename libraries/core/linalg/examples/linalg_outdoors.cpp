// A scale for a market stall. Its sensor feels the temperature too, so the known weights were
// weighed on a cold morning and in the sun. And a ball's height, which is a curve.
#include <cstdio>
#include <vtr/linalg/fit.hpp>

using namespace vtr::linalg;

int main() {
  // guide: temperature
  const vector<6> readings{{84213, 94652, 107640, 129450, 176037, 96071}};
  const vector<6> celsius{{21, 4, 30, 12, 25, 28}};
  const vector<6> grams{{0, 100, 200, 400, 800, 100}};

  const auto indoors = fit_line(readings, grams);
  const auto anywhere = fit_linear({readings, celsius}, grams, {.typical_miss_below = 2});
  // guide: end
  if (!indoors || !anywhere)
    return std::puts("no fit"), 1;
  // guide: use
  std::printf("from the reading alone:     misses by %.1f g\n", indoors->typical_miss());
  std::printf("and from the temperature:   misses by %.1f g\n", anywhere->typical_miss());
  std::printf("a pear at 4 degrees:        %.1f g\n", (*anywhere)(103340, 4));
  std::printf("a warmer degree changes it: %.2f g\n", anywhere->coefficient(1));
  // guide: end

  // guide: curve
  const vector<5> seconds{{0.0, 0.2, 0.4, 0.6, 0.8}};
  const vector<5> meters{{1.52, 2.71, 3.55, 3.92, 3.99}};
  if (const auto height = fit_polynomial<2>(seconds, meters, {.typical_miss_below = 0.1}))
    std::printf("gravity from a video:       %.1f m/s2\n", -2 * height->coefficient(2));
  // guide: end
}
