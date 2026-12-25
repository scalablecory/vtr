// Calibrates a kitchen scale. Its sensor gives a number that grows with the weight; five
// known weights tell how to get grams out of it.
#include <cstdio>
#include <vtr/linalg/fit.hpp>

using vtr::linalg::fit_line;
using vtr::linalg::vector;

int main() {
  const vector<5> readings{{84213, 95541, 107094, 129870, 175790}};
  const vector<5> grams{{0, 100, 200, 400, 800}};
  const auto scale = fit_line(readings, grams, {.typical_miss_below = 2}); // grams
  if (!scale)
    return std::puts("a loose wire, or a wrong weight"), 1;
  std::printf("an apple: %.1f g\n", (*scale)(104310));
  std::printf("the scale misses its own five weights by %.1f g\n", scale->typical_miss());

  if (!fit_line({{3999812, 4000247, 3999951, 4000096, 4000283}}, grams, {.typical_miss_below = 2}))
    std::puts("a loose wire: refused");
  if (!fit_line(readings, {{0, 100, 200, 40, 800}}, {.typical_miss_below = 2}))
    std::puts("40 typed for 400: refused");
}
