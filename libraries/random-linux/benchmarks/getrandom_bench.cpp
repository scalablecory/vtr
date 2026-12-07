#include <vtr/bench/bench.hpp>
#include <vtr/random/getrandom.hpp>

BENCHMARK("random-linux: getrandom 16 B (one key)", n) {
  vtr::random::getrandom_source s;
  std::byte k[16];
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(s.fill(k));
    vtr::bench::do_not_optimize(k);
  }
}

VTR_BENCH_MAIN
