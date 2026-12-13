// What a barrier costs on this machine, per ring operation's worth: a descriptor store,
// the barrier, and a store standing for the doorbell (here ordinary memory). On x86-64
// dma_wmb and dma_rmb are compiler barriers and dma_mb is mfence; on AArch64 each is one
// dmb osh* (decision 0095).
#include <cstdint>
#include <vtr/barrier/dma.hpp>
#include <vtr/bench/bench.hpp>

namespace {
volatile std::uint32_t ring[16];
volatile std::uint32_t doorbell;

template <void (*Barrier)() noexcept>
void post(std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    ring[i & 15] = static_cast<std::uint32_t>(i);
    Barrier();
    doorbell = static_cast<std::uint32_t>(i);
  }
}
void none() noexcept {}
} // namespace

BENCHMARK("barrier: store, no barrier, doorbell", n) { post<none>(n); }
BENCHMARK("barrier: store, dma_wmb, doorbell", n) { post<vtr::barrier::dma_wmb>(n); }
BENCHMARK("barrier: store, dma_rmb, doorbell", n) { post<vtr::barrier::dma_rmb>(n); }
BENCHMARK("barrier: store, dma_mb, doorbell", n) { post<vtr::barrier::dma_mb>(n); }

VTR_BENCH_MAIN
