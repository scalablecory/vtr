// Connects a packet_device to a stack: transmit through try_transmit, and a receive loop
// that feeds frames to stack::input. Works with any device (VirtIO-net, TAP, simulated).
#pragma once

#include <algorithm>
#include <vtr/coro/task.hpp>
#include <vtr/net/stack.hpp>

namespace vtr::net {

template <io::packet_device D>
void attach_device(stack& s, D& d) noexcept {
  s.attach(
      [](void* ctx, vtr::lease f, [[maybe_unused]] std::uint32_t segment_size) noexcept {
        if constexpr (io::segmenting_packet_device<D>)
          if (segment_size != 0)
            return static_cast<D*>(ctx)->try_transmit_segmented(std::move(f), segment_size);
        return static_cast<D*>(ctx)->try_transmit(std::move(f));
      },
      &d, d.capabilities());
}

// Receives frames until canceled or the device is closed (shut down, for example after
// VirtIO DEVICE_NEEDS_RESET: it gives no more frames). `rx_pool` supplies receive buffers.
// An empty pool waits 1 ms, doubling to 64 ms while it stays empty; any other receive
// failure waits out the stack's device backoff (1 ms doubling to 1 s). Neither spins the
// core: a failure is not a timeout.
template <io::packet_device D>
vtr::task<void> receive_loop(stack& s, D& d, buffer_pool& rx_pool, io::cancel_token t) {
  time::duration pool_wait = detail::rx_retry_delay;
  while (!t.requested()) {
    vtr::lease l = rx_pool.try_acquire();
    if (l.empty()) {
      co_await s.rx_pool_backoff(pool_wait);
      pool_wait = std::min(pool_wait * 2, detail::rx_pool_max_delay);
      continue;
    }
    pool_wait = detail::rx_retry_delay;
    auto c = co_await d.receive(std::move(l), t);
    if (!c.status) {
      if (c.status.error() == io::error::canceled || c.status.error() == io::error::closed ||
          t.requested())
        co_return;
      co_await s.device_backoff();
      continue;
    }
    // Devices that check checksums per frame say so for the frame just received.
    if constexpr (requires { d.rx_checksum_ok(); })
      s.input(std::move(c.buffer), d.rx_checksum_ok());
    else
      s.input(std::move(c.buffer));
  }
}

} // namespace vtr::net
