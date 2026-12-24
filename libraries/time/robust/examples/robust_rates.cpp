// How often a cusum calls for nothing, how soon it finds a change, and how many values a
// p2_quantile needs, counted over many made-up readings.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>
#include <vtr/robust/change.hpp>
#include <vtr/robust/quantile.hpp>

namespace robust = vtr::robust;

namespace {
std::mt19937 bits(1);

double uniform() { return (double(bits()) + 0.5) / 4294967296.0; }
double normal() {
  const double size = std::sqrt(-2 * std::log(uniform()));
  return size * std::cos(6.283185307179586 * uniform());
}

// A false call in so many readings, each like the one before by `alike` (0 to 1).
double readings_per_false_call(double sum, double alike) {
  constexpr std::uint64_t readings = 5'000'000;
  robust::cusum watch(0.5, sum);
  int calls = 0;
  double last = 0;
  for (std::uint64_t i = 0; i < readings; ++i) {
    last = alike * last + std::sqrt(1 - alike * alike) * normal();
    calls += watch.add(last, i).direction != 0;
  }
  return double(readings) / calls;
}

double readings_to_find(double sum) { // a change of one spread
  constexpr int tries = 10'000;
  std::uint64_t all = 0;
  for (int i = 0; i < tries; ++i) {
    robust::cusum watch(0.5, sum);
    std::uint64_t n = 0;
    while (n < 1000 && watch.add(1 + normal(), n).direction == 0)
      ++n;
    all += n + 1;
  }
  return double(all) / tries;
}

double page() { // milliseconds: most are quick, one in 50 waits 300 more
  const double wait = uniform() < 0.02 ? 300 : 0;
  return 20 * std::exp(0.6 * normal()) + wait;
}
} // namespace

int main() {
  std::puts("sum  calls for nothing, once in  the same, readings 0.3 alike  finds a change after");
  for (const double sum : {5.0, 8.0}) { // each in a statement: they share the random numbers
    const double apart = readings_per_false_call(sum, 0);
    const double alike = readings_per_false_call(sum, 0.3);
    const double delay = readings_to_find(sum);
    std::printf("%.0f %20.0f %29.0f %24.1f\n", sum, apart, alike, delay);
  }

  std::printf("\na p2_quantile is %zu bytes\nvalues  the slowest hundredth: usually off by  at "
              "worst of 200\n",
              sizeof(robust::p2_quantile));
  for (const std::size_t count : {300u, 1000u, 3000u, 10'000u}) {
    std::vector<double> off;
    for (int i = 0; i < 200; ++i) {
      robust::p2_quantile most(0.99);
      std::vector<double> kept;
      for (std::size_t n = 0; n < count; ++n) {
        kept.push_back(page());
        most.add(kept.back());
      }
      std::sort(kept.begin(), kept.end());
      const double right = kept[count * 99 / 100];
      off.push_back(100 * std::fabs(most.value() - right) / right);
    }
    std::sort(off.begin(), off.end());
    std::printf("%6zu %30.1f%% %20.1f%%\n", count, off[100], off.back());
  }
}
