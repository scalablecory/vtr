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

// The worst case for first fit and address-ordered free: 512 holes too small for the
// request lie before the block that is allocated and freed, and both walk all of them.
BENCHMARK("allocators: free_list_heap alloc+free 256 B behind 512 small holes", n) {
  alignas(64) static std::byte mem[1 << 20];
  static vtr::alloc::free_list_heap h(mem);
  static bool ready = false;
  if (!ready) {
    static void* small[1024];
    for (auto*& p : small)
      p = h.allocate(32, 16);
    for (int i = 0; i < 1024; i += 2) // every other one: holes that cannot coalesce
      h.deallocate(small[i]);
    ready = true;
  }
  for (std::uint64_t i = 0; i < n; ++i) {
    void* p = h.allocate(256, 16);
    vtr::bench::do_not_optimize(p);
    h.deallocate(p);
  }
}

VTR_BENCH_MAIN
