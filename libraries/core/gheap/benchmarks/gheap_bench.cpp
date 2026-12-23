// The page's own cost, before any heap around it, for one allocation and its free: on one
// core, plain and hardened; the same with a remote list compiled in; and freed by another
// heap (one compare-and-swap a block) and taken back.
//
// Blocks go out and come back in rounds, so 63 allocations of 64 pop the free list and one
// takes the lists over. The descriptor and its key are kept in memory, where a heap has
// them: the compiler would otherwise hold them in registers and drop the count.
#include <algorithm>
#include <vtr/bench/bench.hpp>
#include <vtr/gheap/page.hpp>

using namespace vtr;

namespace {

constexpr std::uint32_t block_bytes = 64, capacity = 1024, round_blocks = 64;
alignas(64) std::byte blocks[std::size_t{block_bytes} * capacity];

enum class freed_by : std::uint8_t { owner, other };

template <freed_by Who = freed_by::owner, class Page>
void churn(std::uint64_t n, Page& page) {
  void* held[round_blocks];
  bench::do_not_optimize(&page); // from here each do_not_optimize may have changed it
  for (std::uint64_t left = n; left > 0;) {
    const std::uint64_t count = std::min<std::uint64_t>(left, round_blocks);
    for (std::uint64_t i = 0; i < count; ++i) {
      held[i] = page.allocate(blocks);
      bench::do_not_optimize(held[i]);
    }
    for (std::uint64_t i = 0; i < count; ++i) {
      if constexpr (Who == freed_by::owner)
        page.deallocate(held[i]);
      else
        page.deallocate_remote(held[i]);
      bench::clobber();
    }
    left -= count;
  }
}

} // namespace

BENCHMARK("gheap page: allocate and free, one core, no hardening", n) {
  gheap::block_page<alloc::local, gheap::no_hardening> page(block_bytes, capacity, {});
  churn(n, page);
}

BENCHMARK("gheap page: allocate and free, one core, hardened", n) {
  gheap::block_page<alloc::local, gheap::hardened> page(block_bytes, capacity,
                                                        gheap::hardened::page_key(0x5eed));
  churn(n, page);
}

BENCHMARK("gheap page: allocate and free by the owner, concurrent, hardened", n) {
  gheap::block_page<alloc::concurrent, gheap::hardened> page(block_bytes, capacity,
                                                             gheap::hardened::page_key(0x5eed));
  churn(n, page);
}

BENCHMARK("gheap page: allocate, freed by another heap (one thread), hardened", n) {
  gheap::block_page<alloc::concurrent, gheap::hardened> page(block_bytes, capacity,
                                                             gheap::hardened::page_key(0x5eed));
  churn<freed_by::other>(n, page);
}

VTR_BENCH_MAIN
