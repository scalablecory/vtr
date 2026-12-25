// Do rare accidents come one by one, or does one bring the next? Soldiers killed by the kick of
// a horse, in 10 corps of the Prussian army over 20 years: Bortkiewicz counted them in 1898.
#include <cstdio>
#include <vtr/fmath/statistics.hpp>

int main() {
  // guide: kicks
  // How many of the 200 yearly reports named no death, one, and two or more.
  const int reports[] = {109, 65, 26};
  const double average = 122.0 / 200; // deaths in a report

  // Poisson's distribution: how often accidents that do not depend on each other come together.
  const double none = vtr::fmath::exp(-average);
  const double one = none * average;
  const double alone[] = {none, one, 1 - none - one}; // the last: two or more

  if (const auto chance = vtr::fmath::chi2_test(reports, alone, {.fitted = 1}))
    std::printf("luck alone differs as much in %.2f of all cases\n", chance->p_value);
  // guide: end
}
