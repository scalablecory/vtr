// The page's own cost, before any heap around it: an allocate and a free on one core, plain
// and hardened, the same with a remote list compiled in, and a block freed by another heap
// (one compare-and-swap) and taken back.
#include <vtr/bench/bench.hpp>
#include <vtr/gheap/page.hpp>

using namespace vtr;

namespace {

constexpr std::uint32_t block_bytes = 64, capacity = 1024;
alignas(64) std::byte blocks[std::size_t{block_bytes} * capacity];

template <class Page>
void churn(std::uint64_t n, Page& page, typename Page::id owner, typename Page::id self) {
  for (std::uint64_t i = 0; i < n; ++i) {
    void* block = page.allocate(blocks);
    bench::do_not_optimize(block);
    page.deallocate(block, owner, self);
  }
}

} // namespace

BENCHMARK("gheap page: allocate and free, one core, no hardening", n) {
  gheap::block_page<alloc::local, gheap::no_hardening> page(block_bytes, capacity, {});
  churn(n, page, {}, {});
}

BENCHMARK("gheap page: allocate and free, one core, hardened", n) {
  gheap::block_page<alloc::local, gheap::hardened> page(block_bytes, capacity,
                                                        gheap::hardened::page_key(0x5eed));
  churn(n, page, {}, {});
}

BENCHMARK("gheap page: allocate and free by the owner, concurrent, hardened", n) {
  gheap::block_page<alloc::concurrent, gheap::hardened> page(block_bytes, capacity,
                                                             gheap::hardened::page_key(0x5eed));
  churn(n, page, {1}, {1});
}

BENCHMARK("gheap page: allocate, freed by another heap (one thread), hardened", n) {
  gheap::block_page<alloc::concurrent, gheap::hardened> page(block_bytes, capacity,
                                                             gheap::hardened::page_key(0x5eed));
  churn(n, page, {1}, {2});
}

VTR_BENCH_MAIN
