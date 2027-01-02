// A hostile virtio-net device: the input is a program of operations mixing legitimate
// traffic (frames delivered, frames sent, polls) with forged used-ring entries (any id,
// any length), skewed used indexes and, with mergeable receive buffers, frames spread over
// several buffers with a forged num_buffers. The first byte chooses the features (event
// index, MRG_RXBUF, INDIRECT_DESC, each on or off) and the driver: one pair, or two
// (VIRTIO_NET_F_MQ with a device of one to four pairs, and a max_virtqueue_pairs forged
// to 0, 0x8000 or 0xffff: review P9D-9). Sub-operations start the second pair, send
// frames for the device to segment (HOST_TSO) and make the device need a reset. The driver
// must not crash, must throw only the kinds its README's Errors names (caught here), must
// not hand out a buffer twice, and after shutdown every buffer is back in its pool.
#include "sim_device.hpp"

#include <cstdint>
#include <vtr/coro/detached.hpp>
#include <vtr/virtio/net.hpp>

using namespace vtr;
using virtio::testing::sim_net_device;

namespace {
template <unsigned Pairs>
using driver = virtio::net_device<sim_net_device, virtio::testing::host_dma, Pairs>;
alignas(64) std::byte dma_memory[driver<2>::memory_needed(16)];

template <class Queue>
struct receiver {
  Queue* q;
  buffer_pool* pool;
  bool (*device_ready)(const void*); // whether the device still runs (not stopped)
  const void* device;
  io::cancel_source stop;
  std::uint64_t frames = 0;
  [[nodiscard]] bool ready() const { return device_ready(device); }
};
template <class Drv>
bool driver_ready(const void* d) {
  return static_cast<const Drv*>(d)->ready();
}

// Receives until stopped. A dropped packet consumed used entries and the receive goes on:
// one too long is a value (message_too_long), one of only bad entries throws io_failure.
// The device's stop ends it: io_failure after DEVICE_NEEDS_RESET, state_conflict (closed)
// after shutdown. Any other kind escapes and crashes the run.
template <class Queue>
task<void> receive_loop(receiver<Queue>& r) {
  while (!r.stop.requested()) {
    io::completion<std::size_t> c{std::unexpected(io::error::canceled), {}};
    try {
      c = co_await r.q->receive(r.pool->try_acquire(), r.stop.token());
    } catch (const vtr::io_failure&) {
      c.status = std::unexpected(io::error::io_failure);
    } catch (const vtr::state_conflict&) {
      co_return;
    }
    if (!c.status) {
      if (c.status.error() == io::error::message_too_long)
        continue;
      if (c.status.error() == io::error::io_failure && r.ready())
        continue;
      co_return;
    }
    if (c.buffer.size() != *c.status)
      __builtin_trap();
    ++r.frames;
  }
}

// An IPv4 TCP frame of `payload` bytes for the device to cut; its checksum field is left
// as is (a device may refuse it: a violation, not a crash).
void tcp_frame(lease& l, std::uint32_t payload) {
  auto f = l.append(54 + payload);
  std::memset(f.data(), 0, f.size());
  f[12] = std::byte{0x08};
  f[14] = std::byte{0x45};
  const auto total = static_cast<std::uint16_t>(40 + payload);
  f[16] = std::byte(static_cast<std::uint8_t>(total >> 8));
  f[17] = std::byte(static_cast<std::uint8_t>(total));
  f[23] = std::byte{6};
  f[46] = std::byte{0x50};
  f[47] = std::byte{0x18}; // PSH, ACK
}

// Sends `frame` (segmented when `segment_size` is not 0). What a transmit throws (decision 0096)
// is caught here, kind by kind: a frame refused (invalid_argument), a stopped device
// (state_conflict, closed) or one that failed (io_failure); any other kind crashes the run.
template <class Queue>
void transmit(Queue& q, lease frame, std::uint32_t segment_size) {
  try {
    if (segment_size != 0)
      (void)q.try_transmit_segmented(std::move(frame), segment_size);
    else
      (void)q.try_transmit(std::move(frame));
  } catch (const vtr::invalid_argument&) {
  } catch (const vtr::state_conflict&) {
  } catch (const vtr::io_failure&) {
  }
}

template <unsigned Pairs>
void run(const std::uint8_t* data, std::size_t size) {
  using drv_t = driver<Pairs>;
  using queue_t = typename drv_t::net_queue;
  const std::uint8_t mode = size ? data[0] : 0;
  sim_net_device::options o;
  if (mode & 1)
    o.features &= ~virtio::feature::ring_event_idx; // both notification schemes
  if constexpr (Pairs > 1) {
    o.pairs = static_cast<std::uint16_t>(1 + ((mode >> 5) & 3));
    if (mode & 0x10)
      o.reported_pairs = (mode & 0x80) ? 0x8000 : ((mode & 0x40) ? 0xffff : 0);
  }
  sim_net_device dev(o);
  virtio::testing::host_dma dma;
  fixed_buffer_pool<2048, 24> rx_pool, pool, rx1;
  {
    drv_t drv;
    virtio::net_config nc;
    nc.queue_size = 16;
    nc.mergeable_rx = !(mode & 2);
    nc.indirect_desc = !(mode & 4);
    if (!drv.init(dev, dma, std::span(dma_memory, drv_t::memory_needed(16)), rx_pool, nc))
      __builtin_trap();
    if (drv.pairs() > Pairs || (Pairs > 1 && (mode & 0x10) && drv.pairs() != 1))
      __builtin_trap(); // a forged pair count is never taken
    queue_t& q0 = drv.queue(0);
    receiver<queue_t> r{&q0, &pool, &driver_ready<drv_t>, &drv, {}};
    receiver<queue_t> r1{&drv.queue(Pairs - 1), &pool, &driver_ready<drv_t>, &drv, {}};
    bool started1 = false;
    start_detached(receive_loop(r));
    std::byte frame[1600]{};
    const auto poll_all = [&] {
      q0.poll();
      if (started1 || Pairs > 1)
        drv.queue(Pairs - 1).poll();
    };
    for (std::size_t i = 1; i + 4 <= size; i += 4) {
      const std::uint8_t op = data[i] & 7;
      const std::uint16_t a = static_cast<std::uint16_t>(data[i + 1] | (data[i + 2] << 8));
      const std::uint8_t b = data[i + 3];
      // The pair an operation goes to: the second one with two pairs and bit 6.
      const std::uint16_t pair = (Pairs > 1 && (data[i] & 0x40)) ? 1 : 0;
      queue_t& q = drv.queue(pair);
      switch (op) {
      case 0: // a forged used entry
        dev.inject_used(static_cast<unsigned>(2 * pair + (b & 1)), a,
                        static_cast<std::uint32_t>(b) * 13);
        break;
      case 1:
        dev.skew_used(static_cast<unsigned>(2 * pair + (b & 1)), a);
        break;
      case 2: { // a real frame from the wire
        const std::size_t n = 14 + (a % 1500);
        frame[0] = std::byte{b};
        (void)dev.deliver(std::span(frame, n), pair);
        break;
      }
      case 3: { // a real transmit
        if (pool.available() != 0) {
          lease l = pool.try_acquire();
          l.append(static_cast<std::uint32_t>(14 + a % 1500));
          transmit(q, std::move(l), 0);
        }
        break;
      }
      case 4:
        dev.sent.clear();
        dev.sent_pair.clear();
        break;
      case 5:
        (void)drv.link_changed();
        dev.link = (b & 1) != 0;
        break;
      case 6: { // a frame spread over buffers of at most `a` bytes, num_buffers forged or not
        dev.rx_buffer_limit = a % 1600; // 0: whole buffers
        dev.force_num_buffers = (b & 0x80) ? (b & 7) : -1;
        dev.overlong_first_len = (b & 0x40) != 0 && (b & 0x80) == 0;
        dev.bad_first_id = (b & 0x20) != 0 && (b & 0x80) == 0;
        const std::size_t n = 14 + (b % 1501);
        frame[0] = std::byte{b};
        (void)dev.deliver(std::span(frame, n), pair);
        break;
      }
      default:
        switch ((data[i] >> 4) & 3) {
        case 1: // the second pair's core starts it (refused past pairs(), or twice)
          if constexpr (Pairs > 1)
            if (drv.queue(1).start(rx1).has_value() && !started1) {
              started1 = true;
              start_detached(receive_loop(r1));
            }
          break;
        case 2: { // a frame for the device to cut
          if (pool.available() != 0) {
            lease l = pool.try_acquire();
            tcp_frame(l, a % 1900);
            transmit(q, std::move(l), 1 + b * 8u);
          }
          break;
        }
        case 3:
          if (b == 0x5a) // rarely: the device stops for good
            dev.enter_needs_reset();
          break;
        default:
          break;
        }
        poll_all();
        break;
      }
      if (!(data[i] & 8)) // else the next operation runs first: forged entries pile up
        poll_all();
    }
    r.stop.request_cancel();
    r1.stop.request_cancel();
    poll_all();
    drv.shutdown();
    poll_all();
  }
  // Everything back: posted receive buffers, in-flight transmits, the receivers' buffers.
  if (rx_pool.available() + pool.available() + rx1.available() != 72)
    __builtin_trap();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size && (data[0] & 8))
    run<2>(data, size);
  else
    run<1>(data, size);
  return 0;
}
