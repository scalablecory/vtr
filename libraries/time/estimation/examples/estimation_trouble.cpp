// A filter that is told a wrong size of the noise, and a test of how often "give or take" is
// true.
#include <cmath>
#include <cstdio>
#include <random>
#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/estimation/regression.hpp>

namespace estimation = vtr::estimation;

namespace {
std::mt19937 random_bits(3);
double noise() { // about 1 in size
  double sum = 0;
  for (int i = 0; i < 12; ++i)
    sum += double(random_bits()) / 4294967296.0 - 0.5;
  return sum;
}

const estimation::clock_noise wander{.q1 = 1e-10, .q2 = 1e-15};
const vtr::linalg::vector<2> offset_only{{1, 0}};

estimation::ud_kalman<2> fresh() {
  estimation::ud_kalman<2> clock;
  clock.init({}, vtr::linalg::matrix<2, 2>::diagonal({1, 1e-8}));
  return clock;
}

// guide: surprise
// How surprised a filter is on average, when readings are off by 5 ms and it was told `told`.
// 1 is right.
double surprise(double told) {
  auto clock = fresh();
  double sum = 0;
  for (int minute = 0; minute < 2000; ++minute) {
    clock.predict(estimation::clock_transition2(60), estimation::clock_process_noise2(wander, 60));
    const auto seen = clock.update(offset_only, 0.005 * noise(), told * told);
    sum += seen.residual * seen.residual / seen.variance;
  }
  return sum / 2000;
}
// guide: end

} // namespace

int main() {
  // One after the other: they share the random numbers, and arguments have no fixed order.
  std::printf("told 5 ms: %.2f", surprise(0.005));
  std::printf(", told 1 ms: %.2f", surprise(0.001));
  std::printf(", told 20 ms: %.2f\n", surprise(0.020));

  // guide: count
  int held = 0;
  for (int tank = 0; tank < 1000; ++tank) {
    estimation::weighted_line level;
    for (int hour = 0; hour < 24; ++hour)
      level.add(hour, 800 - 8.5 * hour + 10 * noise(), 1 / 100.0);
    const double empty = -level.predict(0) / level.slope();
    const double sure = 2 * std::sqrt(level.predict_variance(empty)) / std::fabs(level.slope());
    held += std::fabs(empty - 800 / 8.5) <= sure;
  }
  std::printf("%d of 1000 tanks were empty within the time given\n", held);
  // guide: end
}
