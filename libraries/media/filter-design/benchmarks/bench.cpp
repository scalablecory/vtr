#include <array>
#include <vtr/bench/bench.hpp>
#include <vtr/filter_design/design.hpp>
BENCHMARK("filter-design: representative operation", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = vtr::filter_design::peaking(48000, 1000 + static_cast<double>(i % 17), .707, 3);
    vtr::bench::do_not_optimize(r);
  }
}
VTR_BENCH_MAIN
