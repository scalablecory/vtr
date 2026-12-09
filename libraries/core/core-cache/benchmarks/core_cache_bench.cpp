// The cost of a local allocate and free (the common path: no atomics), and of a remote
// free, amortized over its batch, its send and the owner's collect.
#include <vtr/bench/bench.hpp>
#include <vtr/core-cache/core_cache.hpp>

#include <thread>

using namespace vtr;

namespace {
alignas(64) std::byte region[4 << 20];
} // namespace

BENCHMARK("core-cache: allocate and free 64 bytes on its own core", n) {
  core_cache::core_heaps<1> h(region);
  auto& c = h.on(0);
  for (std::uint64_t i = 0; i < n; ++i) {
    void* p = c.allocate(64);
    bench::do_not_optimize(p);
    c.deallocate(p);
  }
}

BENCHMARK("core-cache: free another core's block (batch of 32, sent and collected)", n) {
  core_cache::core_heaps<2, 32> h(region);
  auto& owner = h.on(0);
  auto& other = h.on(1);
  for (std::uint64_t i = 0; i < n; ++i) {
    void* p = owner.allocate(64);
    bench::do_not_optimize(p);
    other.deallocate(p);
    if ((i & 31) == 31)
      owner.collect();
  }
  (void)other.flush();
  owner.collect();
}

// Two cores at once, each allocating and freeing on its own cache: the caches sit next to
// each other in one array, so any line they share is written from both threads.
BENCHMARK("core-cache: two threads allocate and free 64 bytes, each on its own core", n) {
  static core_cache::core_heaps<2> h(region);
  auto work = [n](std::size_t core) {
    auto& c = h.on(core);
    for (std::uint64_t i = 0; i < n; ++i) {
      void* p = c.allocate(64);
      bench::do_not_optimize(p);
      c.deallocate(p);
    }
  };
  std::thread other(work, 1);
  work(0);
  other.join();
}

VTR_BENCH_MAIN
