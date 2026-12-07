// Connects a packet_device to a stack: transmit through try_transmit, and a receive loop
// that feeds frames to stack::input. Works with any device (VirtIO-net, TAP, simulated).
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/net/stack.hpp>

namespace vtr::net {

template <io::packet_device D>
void attach_device(stack& s, D& d) noexcept {
  s.attach([](void* ctx,
              vtr::lease f) noexcept { return static_cast<D*>(ctx)->try_transmit(std::move(f)); },
           &d, d.capabilities());
}

// Receives frames until canceled or the device fails. `rx_pool` supplies receive buffers;
// when it is empty the loop retries after the stack's next poll.
template <io::packet_device D>
vtr::task<void> receive_loop(stack& s, D& d, buffer_pool& rx_pool, io::cancel_token t) {
  for (;;) {
    vtr::lease l = rx_pool.try_acquire();
    if (l.empty()) {
      co_await s.next_poll();
      continue;
    }
    auto c = co_await d.receive(std::move(l), t);
    if (!c.status) {
      if (c.status.error() == io::error::canceled || t.requested())
        co_return;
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
