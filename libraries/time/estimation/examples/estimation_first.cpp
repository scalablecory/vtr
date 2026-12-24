// Says when a tank will be empty, and how sure that is, from a poor gauge read each hour.
#include <cmath>
#include <cstdio>
#include <vtr/estimation/regression.hpp>

namespace estimation = vtr::estimation;

int main() {
  const double litres[] = {803, 781, 789, 770, 757, 771, 735, 741, 727, 713, 721, 699,
                           678, 694, 668, 657, 665, 641, 643, 620, 631, 607, 598, 604};
  const double gauge = 10; // it is off by about this much, one way or the other

  estimation::weighted_line level;
  double hour = 0;
  for (const double reading : litres)
    level.add(hour++, reading, 1 / (gauge * gauge));

  const double empty = -level.predict(0) / level.slope();
  const double sure = 2 * std::sqrt(level.predict_variance(empty)) / std::fabs(level.slope());
  std::printf("loses %.1f litres an hour; empty at hour %.0f, give or take %.0f\n", -level.slope(),
              empty, sure);
}
