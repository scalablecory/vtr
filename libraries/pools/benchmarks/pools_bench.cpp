#include <vtr/bench/bench.hpp>
#include <vtr/pools/buffer_pool.hpp>

BENCHMARK("pools: buffer acquire+release", n) {
  static vtr::fixed_buffer_pool<2048, 64> pool;
  for (std::uint64_t i = 0; i < n; ++i) {
    auto l = pool.try_acquire();
    vtr::bench::do_not_optimize(l.storage());
  }
}

VTR_BENCH_MAIN
