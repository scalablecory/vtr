// A stack's TCP buffers as two growing pools (decision 0113 item 8): the receive and send
// paged_buffer_pools a composition hands its stack as `tcp_pools` (stack_config.hpp says
// when a connection holds a buffer of each). An idle stack's pools hold nothing; each holds
// at most its current slab and one spare once its buffers are back (paged_buffer_pool.hpp).
#pragma once

#include <cstdint>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/net/stack_config.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace vtr::net {

// The receive and send pools of one stack, the second of its stack_config's tcp_tx_buffer
// size (the stack asserts it). Must outlive the stack; A, as paged_buffer_pool's, must
// outlive the pools.
template <alloc::allocator A = alloc::pages>
struct tcp_buffer_pools {
  constexpr explicit tcp_buffer_pools(std::uint32_t tx_bytes = default_tcp_buffer,
                                      A source = A{}) noexcept
      : rx(default_tcp_buffer, source), tx(tx_bytes, source) {}
  constexpr explicit tcp_buffer_pools(const stack_config& cfg, A source = A{}) noexcept
      : tcp_buffer_pools(cfg.tcp_tx_buffer, source) {}

  // The two pools as the stack takes them.
  [[nodiscard]] tcp_pools pools() noexcept { return {rx, tx}; }

  paged_buffer_pool<A> rx; // what the connections received and nobody has read
  paged_buffer_pool<A> tx; // their send rings
};

} // namespace vtr::net
