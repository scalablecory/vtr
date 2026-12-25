// What a virtio-blk request costs the driver: building the chain, publishing it, taking
// the used entry and resuming the caller, against the simulated device (whose copy to its
// RAM disk is included). A 4 KiB read, and a 4 KiB write, and both with timed_disk's limit.
// Its clock is a number that stands still: reading a real one is not included.
#include "sim_blk_device.hpp"
#include "sim_device.hpp" // host_dma

#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/time/time.hpp>
#include <vtr/virtio/blk.hpp>
#include <vtr/virtio/timed_disk.hpp>

using namespace vtr;
using driver = virtio::blk_device<virtio::testing::sim_blk_device, virtio::testing::host_dma>;
using timed =
    virtio::timed_disk<virtio::testing::sim_blk_device, virtio::testing::host_dma, exec::executor>;

namespace {
alignas(64) std::byte dma_memory[driver::memory_needed(128)];
alignas(4096) std::byte buf[4096];

struct still_clock {
  time::instant now() const noexcept { return {}; }
};

task<void> reads(auto& d, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto c = co_await d.read_blocks(i % 256, 8, lease::borrow(buf));
    bench::do_not_optimize(c);
  }
}
task<void> writes(auto& d, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = lease::borrow(buf);
    l.commit(4096);
    auto c = co_await d.write_blocks((i % 256) * 8, std::move(l));
    bench::do_not_optimize(c);
  }
}
void run(auto& drv, auto body, std::uint64_t n) {
  virtio::testing::sim_blk_device dev;
  virtio::testing::host_dma dma;
  if (!drv.init(dev, dma, dma_memory, {}))
    return;
  start_detached(body(drv, n));
  while (drv.poll()) {
  }
  drv.shutdown();
}
void run_plain(std::uint64_t n, auto body) {
  driver drv;
  run(drv, body, n);
}
void run_timed(std::uint64_t n, auto body) {
  still_clock clock;
  exec::executor loop{time::clock_ref(clock)};
  timed drv(loop);
  run(drv, body, n);
}
} // namespace

BENCHMARK("virtio-blk: 4 KiB read through the simulated device", n) { run_plain(n, reads<driver>); }
BENCHMARK("virtio-blk: 4 KiB write through the simulated device", n) {
  run_plain(n, writes<driver>);
}
BENCHMARK("virtio-blk: 4 KiB read, with a time limit", n) { run_timed(n, reads<timed>); }
BENCHMARK("virtio-blk: 4 KiB write, with a time limit", n) { run_timed(n, writes<timed>); }

VTR_BENCH_MAIN
