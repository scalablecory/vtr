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

// Bursts: `burst` frames sent (or delivered) before the driver polls (or the first is taken),
// 1514 bytes each; an operation is one frame. The model's device is one of two extremes:
// at_once handles a notification before it returns, so with the event index it asks for one at
// every frame; busy handles the first after the burst, as a device does that is still at it when
// the next frames come. Returns the notifications the device had.
enum class device { at_once, busy };
constexpr std::size_t burst_frame = 1514;

unsigned transmit_bursts(std::uint64_t n, std::size_t burst, device kind) {
  fixture f(true);
  bench::hide(burst);
  std::size_t size = burst_frame;
  bench::hide(size);
  const unsigned before = f.dev.notifications;
  for (std::uint64_t sent = 0; sent < n; sent += burst) {
    f.dev.hold_tx = kind == device::busy;
    for (std::size_t i = 0; i < burst; ++i) {
      lease frame = f.pool.try_acquire();
      frame.append(static_cast<std::uint32_t>(size));
      if (!f.drv.try_transmit(std::move(frame)))
        __builtin_trap();
    }
    if (kind == device::busy)
      f.dev.release_tx();
    f.drv.poll();
  }
  return f.dev.notifications - before;
}

unsigned receive_bursts(std::uint64_t n, std::size_t burst) {
  fixture f(true);
  bench::hide(burst);
  const std::vector<std::byte> frame(burst_frame, std::byte{0x5a});
  const unsigned before = f.dev.notifications;
  for (std::uint64_t taken = 0; taken < n; taken += burst) {
    for (std::size_t i = 0; i < burst; ++i)
      f.dev.deliver(frame);
    for (std::size_t i = 0; i < burst; ++i) {
      auto a = f.drv.receive(f.pool.try_acquire());
      if (!a.await_ready())
        __builtin_trap();
      auto c = a.await_resume();
      bench::do_not_optimize(c.buffer.size());
    }
  }
  return f.dev.notifications - before;
}

// Notifications for each burst, which no load changes: printed once, before the times.
void print_notifications() {
  constexpr unsigned bursts = 256; // more frames than the queue holds, at every size
  std::printf("# notifications for a burst of   1     8    64 frames\n");
  const auto line = [](const char* what, auto&& run) {
    std::printf("# %-26s", what);
    for (const unsigned burst : {1u, 8u, 64u})
      std::printf(" %5.2f",
                  static_cast<double>(run(std::uint64_t{bursts} * burst, burst)) / bursts);
    std::printf("\n");
  };
  line("sent, device at once", [](std::uint64_t n, std::size_t burst) {
    return transmit_bursts(n, burst, device::at_once);
  });
  line("sent, device busy",
       [](std::uint64_t n, std::size_t burst) { return transmit_bursts(n, burst, device::busy); });
  line("received", [](std::uint64_t n, std::size_t burst) { return receive_bursts(n, burst); });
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

BENCHMARK("virtio: transmit in bursts of 1, a frame", n) { transmit_bursts(n, 1, device::busy); }
BENCHMARK("virtio: transmit in bursts of 8, a frame", n) { transmit_bursts(n, 8, device::busy); }
BENCHMARK("virtio: transmit in bursts of 64, a frame", n) { transmit_bursts(n, 64, device::busy); }
BENCHMARK("virtio: transmit in bursts of 64, a notification each", n) {
  transmit_bursts(n, 64, device::at_once);
}
BENCHMARK("virtio: receive in bursts of 1, a frame", n) { receive_bursts(n, 1); }
BENCHMARK("virtio: receive in bursts of 8, a frame", n) { receive_bursts(n, 8); }
BENCHMARK("virtio: receive in bursts of 64, a frame", n) { receive_bursts(n, 64); }

int main(int argc, char** argv) {
  print_notifications();
  return bench::main(argc, argv);
}
