// What callers pay for, the same two measures as allocators-hosted's mmap_bench: a region
// whose every page is touched, and one that is not touched (which Windows still charges
// against the commit limit).
#include <vtr/allocators_windows/virtual_provider.hpp>
#include <vtr/bench/bench.hpp>

BENCHMARK("allocators-windows: commit 2 MiB, touch every page, release", n) {
  vtr::alloc::virtual_provider p;
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = p.allocate(2u << 20, 4096);
    if (!r)
      __builtin_trap();
    for (std::size_t off = 0; off < r->size(); off += 4096)
      (*r)[off] = std::byte{1};
    vtr::bench::do_not_optimize(r->data());
    p.deallocate(*r, 4096);
  }
}

BENCHMARK("allocators-windows: commit and release 64 KiB, untouched", n) {
  vtr::alloc::virtual_provider p;
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = p.allocate(64 * 1024, 4096);
    vtr::bench::do_not_optimize(r);
    if (r)
      p.deallocate(*r, 4096);
  }
}

VTR_BENCH_MAIN
