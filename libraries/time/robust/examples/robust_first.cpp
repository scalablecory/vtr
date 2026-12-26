// Throws out the readings of a thermometer that cannot be, a reading each minute, in degrees.
#include <cstdio>
#include <vtr/core/output.hpp>
#include <vtr/robust/outliers.hpp>

namespace robust = vtr::robust;

int main() {
  robust::outliers<31> odd({.sigmas = 10, .step = 0.01}); // it shows hundredths of a degree
  double all = 0, good = 0;
  int minutes = 0, thrown_out = 0;
  for (double celsius; std::scanf("%lf", &celsius) == 1; ++minutes) {
    all += celsius;
    if (odd.add(celsius)) {
      ++thrown_out;
      std::printf("minute %4d: %.2f C thrown out\n", minutes, celsius);
    } else {
      good += celsius;
    }
  }
  if (!std::feof(stdin) || minutes == 0)
    return std::fprintf(stderr, "reading %d is no number\n", minutes + 1), 1;
  std::printf("average: %.2f C, with all of them %.2f C\n", good / (minutes - thrown_out),
              all / minutes);
  return vtr::end_of_output();
}
