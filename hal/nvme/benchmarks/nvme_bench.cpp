// What an NVMe command costs the driver: building the submission entry (and PRPs),
// ringing the doorbell, taking the completion by phase and resuming the caller, against
// the simulated controller (whose copy to its RAM disk is included). A 4 KiB read, a
// 4 KiB write, and a 16 KiB write from a misaligned start (a PRP list).
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/nvme/nvme.hpp>
#include <vtr/nvme/testing/sim_controller.hpp>

using namespace vtr;
using driver = nvme::device<nvme::testing::sim_controller, nvme::testing::host_dma>;

namespace {
alignas(4096) std::byte dma_memory[driver::memory_needed];
alignas(4096) std::byte buf[20480];

task<void> reads(driver& d, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto c = co_await d.read_blocks((i % 256) * 8, 8, lease::borrow({buf, 4096}));
    bench::do_not_optimize(c);
  }
}
task<void> writes(driver& d, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = lease::borrow({buf, 4096});
    l.commit(4096);
    auto c = co_await d.write_blocks((i % 256) * 8, std::move(l));
    bench::do_not_optimize(c);
  }
}
task<void> list_writes(driver& d, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = lease::borrow(buf);
    l.set_region(4, 16384);
    auto c = co_await d.write_blocks((i % 64) * 32, std::move(l));
    bench::do_not_optimize(c);
  }
}
template <class Body>
void run(std::uint64_t n, Body body) {
  nvme::testing::sim_controller dev;
  nvme::testing::host_dma dma;
  driver drv;
  if (!drv.init(dev, dma, dma_memory, {}))
    return;
  start_detached(body(drv, n));
  while (drv.poll()) {
  }
  drv.shutdown();
}
} // namespace

BENCHMARK("nvme: 4 KiB read through the simulated controller", n) { run(n, reads); }
BENCHMARK("nvme: 4 KiB write through the simulated controller", n) { run(n, writes); }
BENCHMARK("nvme: 16 KiB write from a misaligned start (PRP list)", n) { run(n, list_writes); }

VTR_BENCH_MAIN
