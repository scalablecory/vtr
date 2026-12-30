// Connects a packet_device to a stack: transmit through try_transmit, and a receive loop
// that feeds frames to stack::input. Works with any device (VirtIO-net, TAP, simulated).
#pragma once

#include <algorithm>
#include <span>
#include <type_traits>
#include <vtr/coro/task.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/steering.hpp>

namespace vtr::net {

namespace detail {
// The stack's transmit hook for a `D` (stack::transmit_fn), with `Edit` applied to each
// frame's bytes first unless it is nullptr (attach_device's second form).
template <io::packet_device D, auto Edit>
io::result<void> transmit_to(void* ctx, vtr::lease f,
                             [[maybe_unused]] std::uint32_t segment_size) noexcept {
  try {
    if constexpr (io::segmenting_packet_device<D>)
      if (segment_size != 0)
        return static_cast<D*>(ctx)->try_transmit_segmented(std::move(f), segment_size);
    if constexpr (!std::is_null_pointer_v<decltype(Edit)>)
      Edit(f.bytes());
    return static_cast<D*>(ctx)->try_transmit(std::move(f));
  } catch (const vtr::failure& failed) {
    return std::unexpected(failed.code());
  }
}
} // namespace detail

// The stack's transmit hook is noexcept and takes a code (stack::transmit_fn): a device's
// thrown failure (decision 0096: a refused frame, a failed device) becomes its code here,
// the frame dropped. This and the receive loops' catch are netstack's conversion boundary
// for packet devices (README, Errors).
template <io::packet_device D>
void attach_device(stack& s, D& d) noexcept {
  s.attach(&detail::transmit_to<D, nullptr>, &d, d.capabilities());
}

// As attach_device above, with `Edit` (a `void(std::span<std::byte>) noexcept` function)
// applied to each frame's bytes before the device takes it: a host option's rewrite of
// what the stack sends, which a composition without the option does not link (decision
// 0112: the link-local option's `linklocal::broadcast_link_local_arp`, RFC 3927 2.5). Not
// applied to a frame the device segments (TCP only).
template <auto Edit, io::packet_device D>
  requires std::is_nothrow_invocable_v<decltype(Edit), std::span<std::byte>>
void attach_device(stack& net, D& device) noexcept {
  net.attach(&detail::transmit_to<D, Edit>, &device, device.capabilities());
}

// What receive_loop calls after each frame by default: nothing, so a loop given no hook has
// no call, field or test for one.
struct no_input_hook {
  void operator()() const noexcept {}
};

// Receives frames until canceled or the device is closed (shut down by its owner: it gives
// no more frames). `rx_pool` supplies receive buffers. An empty pool waits 1 ms, doubling to
// 64 ms while it stays empty; any other receive failure, thrown (a failed device's
// io_failure) or a value, waits out the stack's device backoff (1 ms doubling to 1 s).
// Neither spins the core: a failure is not a timeout. `after` (a `void() noexcept`
// callable) is called after the stack took each frame, on this core: an observer of what
// the frame changed (a host's event log reads its connections' acknowledged marks). It must
// not suspend, throw or close the stack.
template <io::packet_device D, class After = no_input_hook>
  requires std::is_nothrow_invocable_v<After&>
vtr::task<void> receive_loop(stack& s, D& d, buffer_pool& rx_pool, io::cancel_token t,
                             After after = {}) {
  time::duration pool_wait = detail::rx_retry_delay;
  while (!t.requested()) {
    vtr::lease frame = rx_pool.try_acquire();
    if (frame.empty()) {
      co_await s.rx_pool_backoff(pool_wait);
      pool_wait = std::min(pool_wait * 2, detail::rx_pool_max_delay);
      continue;
    }
    pool_wait = detail::rx_retry_delay;
    io::completion<std::size_t> c{std::unexpected(io::error::io_failure), {}};
    try {
      c = co_await d.receive(std::move(frame), t);
    } catch (const vtr::failure& f) { // the device's failure (decision 0096): its code
      c.status = std::unexpected(f.code());
    }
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
    if constexpr (!std::is_same_v<After, no_input_hook>)
      after();
  }
}

struct steering_stats {
  std::uint64_t forwarded = 0; // frames handed to the core that owns them
  std::uint64_t broadcast = 0; // frames for every core (address resolution)
  std::uint64_t dropped = 0;   // fragmented TCP (net/steering.hpp)
};

// receive_loop for a stack that does not get every frame: only one for which
// `keeps(frame, l4_checksum_ok)` is true, a function that does with the others what is to be done.
// It is called on this core and must not block.
template <io::packet_device D, class Keeps>
  requires std::is_nothrow_invocable_r_v<bool, Keeps&, std::span<const std::byte>, bool>
vtr::task<void> sorting_receive_loop(stack& on, D& device, buffer_pool& rx_pool, Keeps keeps,
                                     io::cancel_token stop) {
  time::duration pool_wait = detail::rx_retry_delay;
  while (!stop.requested()) {
    vtr::lease into = rx_pool.try_acquire();
    if (into.empty()) {
      co_await on.rx_pool_backoff(pool_wait);
      pool_wait = std::min(pool_wait * 2, detail::rx_pool_max_delay);
      continue;
    }
    pool_wait = detail::rx_retry_delay;
    io::completion<std::size_t> got{std::unexpected(io::error::io_failure), {}};
    try {
      got = co_await device.receive(std::move(into), stop);
    } catch (const vtr::failure& failed) { // as receive_loop
      got.status = std::unexpected(failed.code());
    }
    if (!got.status) {
      if (got.status.error() == io::error::canceled || got.status.error() == io::error::closed ||
          stop.requested())
        co_return;
      co_await on.device_backoff();
      continue;
    }
    bool checksum_ok = false;
    if constexpr (requires { device.rx_checksum_ok(); })
      checksum_ok = device.rx_checksum_ok();
    if (keeps(std::span<const std::byte>(got.buffer.bytes()), checksum_ok))
      on.input(std::move(got.buffer), checksum_ok);
  }
}

// receive_loop for core `self` of several stacks sharing one address (net/steering.hpp):
// each frame `s` does not own goes to `forward(core, frame, l4_checksum_ok)`, which hands a
// copy to that core's stack (and may drop it when that core has no room: a full queue is
// loss, which TCP repairs, never a wait); a frame for every core goes to each other core
// and then to `s`. `forward` is called on this core and must not block. `fs` and `stats` outlive
// the task.
template <io::packet_device D, class Forward>
vtr::task<void> steered_receive_loop(stack& s, D& d, buffer_pool& rx_pool, const flow_steering& fs,
                                     std::uint16_t self, Forward forward, steering_stats& stats,
                                     io::cancel_token t) {
  // The steering and the stack's ephemeral share are the same split, or replies to the
  // flows a core opens are steered to another (review P9D-7).
  VTR_ASSERT(fs.cores >= 1 && self < fs.cores && s.flow_shares() == fs.cores &&
             s.flow_share() == self);
  const auto keeps = [&fs, &stats, self, forward = std::move(forward)](
                         std::span<const std::byte> frame, bool checksum_ok) mutable noexcept {
    const steer_result r = steer(fs, frame);
    if (r.to == steer_to::drop) {
      ++stats.dropped;
      return false;
    }
    if (r.to == steer_to::owner && r.core != self) {
      ++stats.forwarded;
      forward(r.core, frame, checksum_ok);
      return false;
    }
    if (r.to == steer_to::every_core) {
      ++stats.broadcast;
      for (std::uint16_t i = 0; i < fs.cores; ++i)
        if (i != self)
          forward(i, frame, checksum_ok);
    }
    return true;
  };
  return sorting_receive_loop(s, d, rx_pool, keeps, t);
}

} // namespace vtr::net
