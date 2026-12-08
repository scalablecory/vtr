// What callers pay for: a hosted composition takes its regions (heap, pools) from the
// provider once and then touches them; mapping is lazy, so the cost that matters is the
// first touch of every page, not the mmap call.
#include <cstring>
#include <vtr/allocators_hosted/mmap_provider.hpp>
#include <vtr/bench/bench.hpp>

BENCHMARK("allocators-hosted: map 2 MiB, touch every page, unmap", n) {
  vtr::alloc::mmap_provider p;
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

BENCHMARK("allocators-hosted: map and unmap 64 KiB, untouched", n) {
  vtr::alloc::mmap_provider p;
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = p.allocate(64 * 1024, 4096);
    vtr::bench::do_not_optimize(r);
    if (r)
      p.deallocate(*r, 4096);
  }
}

VTR_BENCH_MAIN
