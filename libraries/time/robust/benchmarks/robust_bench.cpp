// Per-sample costs of the measurement filters.
#include <cstdint>
#include <vector>

#include <vtr/bench/bench.hpp>
#include <vtr/robust/change.hpp>
#include <vtr/robust/creep.hpp>
#include <vtr/robust/moments.hpp>
#include <vtr/robust/outliers.hpp>
#include <vtr/robust/quantile.hpp>
#include <vtr/robust/rolling.hpp>

using namespace vtr::robust;

namespace {
std::int64_t sample(std::uint64_t i) {
  std::uint64_t z = i * 0x9e3779b97f4a7c15ull;
  z = (z ^ (z >> 31)) * 0xbf58476d1ce4e5b9ull;
  return static_cast<std::int64_t>(z >> 44) - (1 << 19);
}
} // namespace

BENCHMARK("robust: rolling window of 63, push + median + MAD + Hampel test", n) {
  static std::vector<std::int64_t> ring(63), sorted(63);
  static std::vector<std::uint64_t> scratch(63);
  rolling_window w(ring, sorted, scratch);
  const hampel h;
  int flagged = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::int64_t x = sample(i);
    flagged += w.full() && h.outlier(w, x);
    w.push(x);
  }
  vtr::bench::do_not_optimize(flagged);
}

BENCHMARK("robust: exact moments add", n) {
  exact_moments m;
  for (std::uint64_t i = 0; i < n; ++i)
    m.add(sample(i));
  vtr::bench::do_not_optimize(m);
}

BENCHMARK("robust: P-squared add", n) {
  p2_quantile q(0.95);
  for (std::uint64_t i = 0; i < n; ++i)
    q.add(static_cast<double>(sample(i)));
  vtr::bench::do_not_optimize(q);
}

BENCHMARK("robust: CUSUM add", n) {
  cusum c(0.5, 5.0);
  int alarms = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    alarms += c.add(static_cast<double>(sample(i)) * 1e-6, i).direction != 0;
  vtr::bench::do_not_optimize(alarms);
}

BENCHMARK("robust: outliers over a window of 31, add", n) {
  outliers<31> filter({.sigmas = 5, .step = 1});
  std::uint64_t out = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    out += filter.add(static_cast<double>(sample(i))) ? 0 : 1;
  vtr::bench::do_not_optimize(out);
}

BENCHMARK("robust: creep add", n) {
  creep watch({.usual = 0, .spread = 3e5});
  std::uint64_t calls = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    calls += watch.add(static_cast<double>(sample(i))) ? 1 : 0;
  vtr::bench::do_not_optimize(calls);
}

VTR_BENCH_MAIN
