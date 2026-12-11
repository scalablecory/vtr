// virtio-net driver costs per frame against the simulated device (tests/sim_device.hpp,
// with transmitted frames not recorded): receive (the device fills a posted buffer, the
// driver completes the waiting receive and reposts a fresh buffer) and transmit (post,
// notify, reclaim on the next poll). The device model's own work (a memcpy into the
// receive buffer, walking the transmit chain) is included.
#include "sim_device.hpp"

#include <vtr/bench/bench.hpp>
#include <vtr/virtio/net.hpp>

using namespace vtr;
using driver = virtio::net_device<virtio::testing::sim_net_device, virtio::testing::host_dma>;

namespace {
alignas(64) std::byte dma_memory[driver::memory_needed(256)];

struct fixture {
  virtio::testing::sim_net_device dev{[] {
    virtio::testing::sim_net_device::options o;
    o.record_tx = false;
    return o;
  }()};
  virtio::testing::host_dma dma;
  fixed_buffer_pool<2048, 512> pool;
  driver drv;
  // `chains`: MRG_RXBUF and INDIRECT_DESC (one descriptor per receive buffer, one ring
  // slot per transmit chain), or the two-descriptor chains without them.
  explicit fixture(bool event_idx, bool chains = true) {
    virtio::net_config nc;
    nc.queue_size = 256;
    nc.event_idx = event_idx;
    nc.mergeable_rx = chains;
    nc.indirect_desc = chains;
    if (!drv.init(dev, dma, dma_memory, pool, nc))
      __builtin_trap();
  }
};

void receive(std::uint64_t n, std::size_t size, bool chains = true) {
  fixture f(true, chains);
  std::vector<std::byte> frame(size, std::byte{0x5a});
  for (std::uint64_t i = 0; i < n; ++i) {
    f.dev.deliver(frame);
    auto a = f.drv.receive(f.pool.try_acquire());
    if (!a.await_ready())
      __builtin_trap();
    auto c = a.await_resume();
    bench::do_not_optimize(c.buffer.size());
  }
}

void transmit(std::uint64_t n, std::size_t size, bool event_idx, bool chains = true) {
  fixture f(event_idx, chains);
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = f.pool.try_acquire();
    l.append(static_cast<std::uint32_t>(size));
    if (!f.drv.try_transmit(std::move(l)))
      __builtin_trap();
    f.drv.poll(); // reclaims the completed descriptor
  }
}
} // namespace

BENCHMARK("virtio: receive a 64-byte frame", n) { receive(n, 64); }
BENCHMARK("virtio: receive a 1514-byte frame", n) { receive(n, 1514); }
BENCHMARK("virtio: transmit a 64-byte frame and reclaim, event index", n) { transmit(n, 64, true); }
BENCHMARK("virtio: transmit a 64-byte frame and reclaim, no event index", n) {
  transmit(n, 64, false);
}
// The same without MRG_RXBUF and INDIRECT_DESC: two direct descriptors per chain.
BENCHMARK("virtio: receive a 1514-byte frame, two-descriptor chains", n) {
  receive(n, 1514, false);
}
BENCHMARK("virtio: transmit a 64-byte frame and reclaim, two-descriptor chains", n) {
  transmit(n, 64, true, false);
}

VTR_BENCH_MAIN
