#include <vtr/bench/bench.hpp>
#include <vtr/gain_curve/compression.hpp>
BENCHMARK("gain-curve: preparation or gain operation", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = vtr::gain_curve::reduction({}, -40 + static_cast<double>(i % 80));
    vtr::bench::do_not_optimize(r);
  }
}
VTR_BENCH_MAIN
