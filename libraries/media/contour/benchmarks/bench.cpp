#include <array>
#include <vtr/bench/bench.hpp>
#include <vtr/contour/model.hpp>
BENCHMARK("contour: representative operation", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = vtr::contour::prepare(48000, {static_cast<double>(i % 101) / 100, .5});
    vtr::bench::do_not_optimize(r);
  }
}
VTR_BENCH_MAIN
