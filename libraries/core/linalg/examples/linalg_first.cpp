// Calibrates a kitchen scale. Its sensor gives a number that grows with the weight; five
// known weights tell how to get grams out of it.
#include <cstdio>
#include <optional>
#include <vtr/linalg/linalg.hpp>

using vtr::linalg::matrix;
using vtr::linalg::vector;

struct calibration {
  double per_step, offset;
  double grams(double reading) const { return per_step * reading + offset; }
};

// Two unknowns and five measurements: the line that misses the measurements the least.
// Nothing if there is no such line, or if it misses them by 2 g and more.
std::optional<calibration> calibrate(const vector<5>& readings, const vector<5>& grams) {
  matrix<5, 2> measured;
  for (std::size_t i = 0; i < 5; ++i) {
    measured(i, 0) = readings[i];
    measured(i, 1) = 1;
  }
  const auto fit = vtr::linalg::lstsq(measured, grams);
  if (!fit.full_rank || fit.residual_norm2 > 5 * (2 * 2))
    return std::nullopt;
  return calibration{fit.x[0], fit.x[1]};
}

int main() {
  const vector<5> readings{{84213, 95541, 107094, 129870, 175790}};
  const vector<5> grams{{0, 100, 200, 400, 800}};
  if (const auto scale = calibrate(readings, grams)) {
    for (std::size_t i = 0; i < 5; ++i)
      std::printf("%3.0f g is shown as %5.1f g\n", grams[i], scale->grams(readings[i]));
    std::printf("an apple: %.1f g\n", scale->grams(104310));
  }
  if (!calibrate({{3999812, 4000247, 3999951, 4000096, 4000283}}, grams))
    std::puts("a loose wire: refused");
  if (!calibrate(readings, {{0, 100, 200, 40, 800}}))
    std::puts("40 typed for 400: refused");
}
