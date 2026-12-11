// A hostile virtio-net device: the input is a program of operations mixing legitimate
// traffic (frames delivered, frames sent, polls) with forged used-ring entries (any id,
// any length), skewed used indexes and, with mergeable receive buffers, frames spread over
// several buffers with a forged num_buffers. The first byte chooses the features (event
// index, MRG_RXBUF, INDIRECT_DESC, each on or off). The driver must not crash, must not
// hand out a buffer twice, and after shutdown every buffer is back in its pool.
#include "sim_device.hpp"

#include <cstdint>
#include <vtr/coro/detached.hpp>
#include <vtr/virtio/net.hpp>

using namespace vtr;
using driver = virtio::net_device<virtio::testing::sim_net_device, virtio::testing::host_dma>;

namespace {
alignas(64) std::byte dma_memory[driver::memory_needed(16)];

struct receiver {
  driver* d;
  buffer_pool* pool;
  io::cancel_source stop;
  std::uint64_t frames = 0;
};

task<void> receive_loop(receiver& r) {
  while (!r.stop.requested()) {
    auto c = co_await r.d->receive(r.pool->try_acquire(), r.stop.token());
    if (!c.status) {
      // A dropped packet (too long, or only bad entries) consumed used entries: go on.
      if (c.status.error() == io::error::message_too_long ||
          c.status.error() == io::error::io_failure)
        continue;
      co_return;
    }
    if (c.buffer.size() != *c.status)
      __builtin_trap();
    ++r.frames;
  }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  virtio::testing::sim_net_device::options o;
  if (size && (data[0] & 1))
    o.features &= ~virtio::feature::ring_event_idx; // both notification schemes
  virtio::testing::sim_net_device dev(o);
  virtio::testing::host_dma dma;
  fixed_buffer_pool<2048, 24> rx_pool, pool;
  {
    driver drv;
    virtio::net_config nc;
    nc.queue_size = 16;
    nc.mergeable_rx = !(size && (data[0] & 2));
    nc.indirect_desc = !(size && (data[0] & 4));
    if (!drv.init(dev, dma, dma_memory, rx_pool, nc))
      __builtin_trap();
    receiver r{&drv, &pool, {}};
    start_detached(receive_loop(r));
    std::byte frame[1600]{};
    for (std::size_t i = 1; i + 4 <= size; i += 4) {
      const std::uint8_t op = data[i] & 7;
      const std::uint16_t a = static_cast<std::uint16_t>(data[i + 1] | (data[i + 2] << 8));
      const std::uint8_t b = data[i + 3];
      switch (op) {
      case 0: // a forged used entry
        dev.inject_used(b & 1, a, static_cast<std::uint32_t>(b) * 13);
        break;
      case 1:
        dev.skew_used(b & 1, a);
        break;
      case 2: { // a real frame from the wire
        const std::size_t n = 14 + (a % 1500);
        frame[0] = std::byte{b};
        (void)dev.deliver(std::span(frame, n));
        break;
      }
      case 3: { // a real transmit
        lease l = pool.try_acquire();
        if (!l.empty()) {
          l.append(static_cast<std::uint32_t>(14 + a % 1500));
          (void)drv.try_transmit(std::move(l));
        }
        break;
      }
      case 4:
        dev.sent.clear();
        break;
      case 5:
        (void)drv.link_changed();
        dev.link = (b & 1) != 0;
        break;
      case 6: { // a frame spread over buffers of at most `a` bytes, num_buffers forged or not
        dev.rx_buffer_limit = a % 1600; // 0: whole buffers
        dev.force_num_buffers = (b & 0x80) ? (b & 7) : -1;
        const std::size_t n = 14 + (b % 1501);
        frame[0] = std::byte{b};
        (void)dev.deliver(std::span(frame, n));
        break;
      }
      default:
        drv.poll();
        break;
      }
      if (!(data[i] & 8)) // else the next operation runs first: forged entries pile up
        drv.poll();
    }
    r.stop.request_cancel();
    drv.poll();
    drv.shutdown();
    drv.poll();
  }
  // Everything back: posted receive buffers, in-flight transmits, the receiver's buffer.
  if (rx_pool.available() + pool.available() != 48)
    __builtin_trap();
  return 0;
}
