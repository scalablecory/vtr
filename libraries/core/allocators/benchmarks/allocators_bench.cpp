#include <vtr/allocators/detail/chunk_carver.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/bench/bench.hpp>

#include <algorithm>
#include <memory>
#include <random>
#include <thread>
#include <vector>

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

// ---- the allocator family (decision 0040)

BENCHMARK("allocators: default_pool allocate+free 256 B (own thread)", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    void* p = vtr::alloc::default_pool::allocate(256);
    vtr::bench::do_not_optimize(p);
    vtr::alloc::default_pool::deallocate(p, 256);
  }
}

BENCHMARK("allocators: default_pool allocate<256>+free (bucket at compile time)", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    void* p = vtr::alloc::default_pool::allocate<256>();
    vtr::bench::do_not_optimize(p);
    vtr::alloc::default_pool::deallocate<256>(p);
  }
}

// Blocks of this thread freed on another (each a compare-and-swap push on this thread's
// inbox) and merged back by one exchange; per block, both sides and the reuse, the thread
// start amortized over 4096 blocks a round.
BENCHMARK("allocators: default_pool free on another thread, merged and reused, per block", n) {
  constexpr std::size_t batch = 4096;
  std::vector<void*> blocks(batch);
  std::uint64_t done = 0;
  while (done < n) {
    const auto k = static_cast<std::size_t>(std::min<std::uint64_t>(batch, n - done));
    for (std::size_t i = 0; i < k; ++i)
      blocks[i] = vtr::alloc::default_pool::allocate(64);
    std::thread([&blocks, k] {
      for (std::size_t i = 0; i < k; ++i)
        vtr::alloc::default_pool::deallocate(blocks[i], 64);
    }).join();
    vtr::bench::do_not_optimize(vtr::alloc::default_pool::collect());
    done += k;
  }
}

namespace {
// n blocks of 64 bytes in bursts of up to 100,000 (25 of the pool's chunks), each burst
// taken and then freed whole: in the order taken, or in a shuffled one, where a free is a
// cache miss and the chunks all empty at the end. Per block, both sides, with the chunks
// taken from the pages and given back.
void run_bursts(std::uint64_t n, bool shuffled) {
  constexpr std::size_t batch = 100'000;
  static std::vector<void*> blocks(batch);
  std::vector<std::uint32_t> order(batch);
  for (std::uint64_t done = 0; done < n;) {
    const auto k = static_cast<std::size_t>(std::min<std::uint64_t>(batch, n - done));
    if (done == 0 || k < batch) { // the last burst is smaller
      for (std::size_t i = 0; i < k; ++i)
        order[i] = static_cast<std::uint32_t>(i);
      if (shuffled)
        std::shuffle(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(k),
                     std::minstd_rand(1));
    }
    for (std::size_t i = 0; i < k; ++i)
      blocks[i] = vtr::alloc::default_pool::allocate(64);
    for (std::size_t i = 0; i < k; ++i)
      vtr::alloc::default_pool::deallocate(blocks[order[i]], 64);
    done += k;
  }
}
} // namespace

BENCHMARK("allocators: default_pool burst of 100,000 x 64 B freed in order, per block", n) {
  run_bursts(n, false);
}

BENCHMARK("allocators: default_pool burst of 100,000 x 64 B freed shuffled, per block", n) {
  run_bursts(n, true);
}

// The default pool's chunk carver (detail/chunk_carver.hpp), measured directly.
BENCHMARK("allocators: chunk carver (local) allocate 64 B", n) {
  using carver = vtr::alloc::pool_detail::chunk_carver<vtr::alloc::pages, vtr::alloc::local>;
  auto a = std::make_unique<carver>(
      vtr::alloc::pages{}, vtr::alloc::pool_detail::chunk_carver_options{.chunk_bytes = 1 << 20});
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(a->allocate(64));
}

BENCHMARK("allocators: chunk carver (concurrent, one thread) allocate 64 B", n) {
  auto a = std::make_unique<vtr::alloc::pool_detail::chunk_carver<>>(
      vtr::alloc::pages{}, vtr::alloc::pool_detail::chunk_carver_options{.chunk_bytes = 1 << 20});
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(a->allocate(64));
}

BENCHMARK("allocators: single_instance_pool allocate+free", n) {
  vtr::alloc::single_instance_pool<> s;
  for (std::uint64_t i = 0; i < n; ++i) {
    void* p = s.allocate(300);
    vtr::bench::do_not_optimize(p);
    s.deallocate(p, 300);
  }
}

BENCHMARK("allocators: page_heap allocate+free one page", n) {
  static std::unique_ptr<std::byte[]> mem(new std::byte[16 << 20]);
  static vtr::alloc::page_heap<> h({mem.get(), 16 << 20});
  for (std::uint64_t i = 0; i < n; ++i) {
    void* p = h.allocate(4096);
    vtr::bench::do_not_optimize(p);
    h.deallocate(p, 4096);
  }
}

VTR_BENCH_MAIN
