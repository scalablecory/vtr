#include <vtr/allocators/heap.hpp>
#include <vtr/bench/bench.hpp>

BENCHMARK("allocators: free_list_heap alloc+free 256 B (8 live)", n) {
  alignas(64) static std::byte mem[1 << 20];
  static vtr::alloc::free_list_heap h(mem);
  void* live[8]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    auto& slot = live[i % 8];
    h.deallocate(slot);
    slot = h.allocate(256, 16);
    vtr::bench::do_not_optimize(slot);
  }
  for (auto* p : live)
    h.deallocate(p);
}

VTR_BENCH_MAIN
