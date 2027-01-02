// The storage of one connection whose memory comes on demand (connection_memory.hpp), with
// the pools beside it, in which tests count. For the harness (harness.hpp); hosted only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/allocators/limited.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/connection_memory.hpp>

namespace vtr::quic::testing {

// connection_storage's numbers for a connection with its memory on demand, over two pools of
// its own, which share a limit of `Limit` bytes.
template <std::size_t StreamBuffer = 16384, std::size_t CryptoBuffer = 8192,
          std::size_t Limit = std::size_t{1} << 26>
struct pooled_connection_storage {
  using limit = alloc::limited<alloc::pages>;
  using pool = paged_buffer_pool<alloc::allocator_ref<limit>>;
  limit left{Limit};
  pool rings{StreamBuffer, left};
  pool handshakes{static_cast<std::uint32_t>(handshake_memory(CryptoBuffer)), left};
  connection_pools pools{rings, handshakes};

  connection_memory memory() noexcept { return pools.memory(); }
};

} // namespace vtr::quic::testing
