// A stack's TCP buffers as two growing pools (decision 0113 item 8): the receive and send
// paged_buffer_pools a composition hands its stack as `tcp_pools`, leased from the page
// source as connections open and returned as they close. An idle stack's pools hold nothing;
// each holds at most its current slab and one spare once its connections close
// (paged_buffer_pool.hpp).
#pragma once

#include <cstdint>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/net/stack_config.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace vtr::net {

// The receive and send pools of one stack, of its stack_config's tcp_rx_buffer and
// tcp_tx_buffer sizes (the stack asserts the sizes). Must outlive the stack; A, as
// paged_buffer_pool's, must outlive the pools.
template <alloc::allocator A = alloc::pages>
struct tcp_buffer_pools {
  constexpr tcp_buffer_pools(std::uint32_t rx_bytes, std::uint32_t tx_bytes,
                             A source = A{}) noexcept
      : rx(rx_bytes, source), tx(tx_bytes, source) {}
  // Pools of `cfg`'s buffer sizes.
  constexpr explicit tcp_buffer_pools(const stack_config& cfg, A source = A{}) noexcept
      : tcp_buffer_pools(cfg.tcp_rx_buffer, cfg.tcp_tx_buffer, source) {}

  // The two pools as the stack takes them.
  [[nodiscard]] tcp_pools pools() noexcept { return {rx, tx}; }

  paged_buffer_pool<A> rx; // the connections' receive buffers
  paged_buffer_pool<A> tx; // their send buffers
};

} // namespace vtr::net
