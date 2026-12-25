// oscillator: the per-pulse cost of the windowed statistics (ADEV, MDEV, TDEV, TIE at ten
// averaging times), of the model update, and of the two objects that hide them.
#include <cstdint>

#include <vtr/bench/bench.hpp>
#include <vtr/oscillator/crystal.hpp>
#include <vtr/oscillator/model.hpp>
#include <vtr/oscillator/statistics.hpp>
#include <vtr/oscillator/steadiest.hpp>

namespace timebase = vtr::timebase;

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

BENCHMARK("oscillator: crystal compare", n) {
  vtr::oscillator::crystal clock(
      {.kind = vtr::oscillator::watch_crystal, .compared_to = timebase::ms(1)});
  for (std::uint64_t i = 0; i < n; ++i) {
    // Ten minutes apart, a room between 18 and 25 C, a clock right to a millisecond or so.
    const double ms = static_cast<double>(i * 7 % 3) - 1;
    vtr::bench::do_not_optimize(clock.compare({.at = timebase::s(600) * static_cast<double>(i + 1),
                                               .offset = timebase::ahead(timebase::ms(ms)),
                                               .celsius = 18.0 + static_cast<double>(i % 8)}));
  }
  vtr::bench::do_not_optimize(clock);
}

BENCHMARK("oscillator: steadiest of two over 16 s, add", n) {
  static vtr::oscillator::steadiest<2> best({.over = timebase::s(16)});
  for (std::uint64_t i = 0; i < n; ++i) {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    const auto first = timebase::ps(static_cast<double>(s >> 54));
    const auto second = timebase::ps(static_cast<double>(s >> 32 & 0xfff));
    vtr::bench::do_not_optimize(best.add({timebase::ahead(first), timebase::ahead(second)}));
  }
}

VTR_BENCH_MAIN
