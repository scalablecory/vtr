// Says when a tank will be empty, and how sure that is, from what its gauge showed each hour.
// For a gauge that is off by about 10 litres: estimation_first 10 < litres.txt
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vtr/estimation/regression.hpp>

namespace estimation = vtr::estimation;

int main(int argc, char** argv) {
  const double gauge = argc == 2 ? std::atof(argv[1]) : 0;
  if (!(gauge > 0)) {
    std::puts("usage: estimation_first 10 < READINGS, for a gauge that is off by about 10");
    return 1;
  }

  estimation::weighted_line level;
  double hour = 0;
  for (double reading; std::scanf("%lf", &reading) == 1;)
    level.add(hour++, reading, 1 / (gauge * gauge));
  if (!std::feof(stdin)) {
    std::printf("reading %.0f is no number\n", hour + 1);
    return 1;
  }
  if (hour < 3 || !(level.slope() < 0)) {
    std::puts(hour < 3 ? "too few readings" : "it is not getting less");
    return 1;
  }

  const double empty = -level.predict(0) / level.slope();
  const double sure = 2 * std::sqrt(level.predict_variance(empty)) / std::fabs(level.slope());
  std::printf("loses %.1f litres an hour; empty at hour %.0f, give or take %.0f\n", -level.slope(),
              empty, sure);
}
