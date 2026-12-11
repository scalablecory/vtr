// oscillator: the per-pulse cost of the windowed statistics (ADEV, MDEV, TDEV, TIE at ten
// averaging times) and of the model update.
#include <cstdint>

#include <vtr/bench/bench.hpp>
#include <vtr/oscillator/model.hpp>
#include <vtr/oscillator/statistics.hpp>

namespace {
std::int64_t x = 0;
std::uint64_t s = 1;
std::int64_t next_phase() {
  s = s * 6364136223846793005ull + 1442695040888963407ull;
  x += 1000 + static_cast<std::int64_t>(s >> 54);
  return x;
}
} // namespace

BENCHMARK("oscillator: statistics push (4 estimators x 10 factors)", n) {
  static vtr::oscillator::pps_statistics<10, 4096> stats;
  for (std::uint64_t i = 0; i < n; ++i)
    stats.push(next_phase());
  vtr::bench::do_not_optimize(stats);
}

BENCHMARK("oscillator: model pulse", n) {
  static vtr::oscillator::model m;
  static double t = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    t += 1;
    m.pulse(t, static_cast<double>(next_phase()) * 1e-12,
            25.0 + 1e-3 * static_cast<double>(s >> 60));
  }
  vtr::bench::do_not_optimize(m);
}

VTR_BENCH_MAIN
