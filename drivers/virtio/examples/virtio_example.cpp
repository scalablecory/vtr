// virtio: the modern virtio-net driver, generic over its transport and DMA. On bare metal
// the transport is PCI (the platform maps the BARs) and DMA addresses are physical; here
// the device model from the driver's tests stands in for QEMU's, so a frame can be
// received and one transmitted with nothing else running.
#include "sim_device.hpp"

#include <cstdio>
#include <cstring>
#include <vtr/virtio/net.hpp>

using namespace vtr;
using driver = virtio::net_device<virtio::testing::sim_net_device, virtio::testing::host_dma>;

int main() {
  alignas(64) static std::byte dma_memory[driver::memory_needed(64)];
  static fixed_buffer_pool<2048, 128> pool; // receive buffers posted to the device, and frames
  virtio::testing::sim_net_device dev;
  virtio::testing::host_dma dma;
  driver drv;
  virtio::net_config nc;
  nc.queue_size = 64;
  if (!drv.init(dev, dma, dma_memory, pool, nc))
    return 1;
  std::printf("negotiated features %llx, link %s\n",
              static_cast<unsigned long long>(drv.features()), drv.link_up() ? "up" : "down");

  // The device delivers a frame; a receive completes at once with it.
  std::byte frame[60]{};
  std::memcpy(frame + 14, "hello", 5);
  dev.deliver(frame);
  auto rx = drv.receive(pool.try_acquire());
  if (!rx.await_ready())
    return 1;
  auto c = rx.await_resume();
  std::printf("received %u bytes\n", c.buffer.size());

  // A frame goes out; the device consumes it and the next poll reclaims its descriptor.
  lease out = pool.try_acquire();
  std::memcpy(out.append(60).data(), frame, 60);
  if (!drv.try_transmit(std::move(out)))
    return 1;
  drv.poll();
  std::printf("device received %zu frame(s) from the driver\n", dev.sent.size());
  return c.buffer.size() == 60 && dev.sent.size() == 1 ? 0 : 1;
}
