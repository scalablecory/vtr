// What a virtio-blk request costs the driver: building the chain, publishing it, taking
// the used entry and resuming the caller, against the simulated device (whose copy to its
// RAM disk is included). A 4 KiB read, and a 4 KiB write.
#include "sim_blk_device.hpp"
#include "sim_device.hpp" // host_dma

#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/virtio/blk.hpp>

using namespace vtr;
using driver = virtio::blk_device<virtio::testing::sim_blk_device, virtio::testing::host_dma>;

namespace {
alignas(64) std::byte dma_memory[driver::memory_needed(128)];
alignas(4096) std::byte buf[4096];

task<void> reads(driver& d, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto c = co_await d.read_blocks(i % 256, 8, lease::borrow(buf));
    bench::do_not_optimize(c);
  }
}
task<void> writes(driver& d, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = lease::borrow(buf);
    l.commit(4096);
    auto c = co_await d.write_blocks((i % 256) * 8, std::move(l));
    bench::do_not_optimize(c);
  }
}
template <class Body>
void run(std::uint64_t n, Body body) {
  virtio::testing::sim_blk_device dev;
  virtio::testing::host_dma dma;
  driver drv;
  if (!drv.init(dev, dma, dma_memory, {}))
    return;
  start_detached(body(drv, n));
  while (drv.poll()) {
  }
  drv.shutdown();
}
} // namespace

BENCHMARK("virtio-blk: 4 KiB read through the simulated device", n) { run(n, reads); }
BENCHMARK("virtio-blk: 4 KiB write through the simulated device", n) { run(n, writes); }

VTR_BENCH_MAIN
