// Says when a tank will be empty, and how sure that is, from what its gauge showed each hour.
// For a gauge that is off by about 10 litres: estimation_first 10 < litres.txt
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vtr/estimation/regression.hpp>

namespace estimation = vtr::estimation;

// The whole word as a number, or one that is none.
double number(const std::string& word) {
  char* end = nullptr;
  const double value = std::strtod(word.c_str(), &end);
  return *end == '\0' && std::isfinite(value) ? value : std::nan("");
}

int main(int argc, char** argv) {
  const double gauge = argc == 2 ? number(argv[1]) : 0;
  if (!(gauge > 0))
    return std::puts("usage: estimation_first 10 < READINGS, for a gauge off by about 10"), 1;

  estimation::weighted_line level;
  int hour = 0;
  for (std::string word; std::cin >> word; ++hour) {
    const double reading = number(word);
    if (std::isnan(reading))
      return std::printf("reading %d is no number\n", hour + 1), 1;
    level.add(hour, reading, 1 / (gauge * gauge));
  }
  if (hour < 3)
    return std::puts("too few readings"), 1;

  // How far the readings lie from the line: about 1 for each beyond the first two, if the gauge
  // is as good as you say.
  const double beyond = hour - 2;
  if (level.residual_ss() > beyond + 5 * std::sqrt(2 * beyond))
    return std::puts("this is no straight line: was it filled, or is the gauge worse?"), 1;
  if (!(level.slope() < 0))
    return std::puts("it is not getting less"), 1;

  const double empty = -level.predict(0) / level.slope();
  const double sure = 2 * std::sqrt(level.predict_variance(empty)) / std::fabs(level.slope());
  std::printf("loses %.1f litres an hour; empty at hour %.0f, give or take %.0f\n", -level.slope(),
              empty, sure);
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the answer cannot be written"), 1;
}
