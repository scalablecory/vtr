#include <vtr/allocators_hosted/mmap_provider.hpp>
#include <vtr/bench/bench.hpp>

BENCHMARK("allocators-hosted: map and unmap 64 KiB", n) {
  vtr::alloc::mmap_provider p;
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = p.allocate(64 * 1024, 4096);
    vtr::bench::do_not_optimize(r);
    if (r)
      p.deallocate(*r, 4096);
  }
}

VTR_BENCH_MAIN
