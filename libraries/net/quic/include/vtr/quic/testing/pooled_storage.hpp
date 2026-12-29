// The storage of one connection whose memory comes on demand (connection_memory.hpp), with
// the pools beside it: tests count in them and take their buffers away. For the harness
// (harness.hpp); hosted only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>
#include <vtr/allocators/limited.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/connection_memory.hpp>

namespace vtr::quic::testing {

// connection_storage's numbers for a connection with its memory on demand, over two pools of
// its own, which share a limit of `Limit` bytes.
template <std::size_t Streams = 16, std::size_t StreamBuffer = 16384,
          std::size_t CryptoBuffer = 8192, std::size_t SentPackets = 128,
          std::size_t Limit = std::size_t{1} << 24, std::size_t SmallRings = 3>
struct pooled_connection_storage {
  using limit = alloc::limited<alloc::pages>;
  using pool = paged_buffer_pool<alloc::allocator_ref<limit>>;
  limit left{Limit};
  pool rings{StreamBuffer, left};
  pool handshakes{static_cast<std::uint32_t>(handshake_memory(CryptoBuffer)), left};
  connection_pools pools{rings, handshakes};
  lean_connection_storage<Streams, SentPackets, SmallRings> records;

  connection_memory memory() noexcept { return records.memory(pools); }

  // Every buffer that `from` could still give, now and until these go back.
  [[nodiscard]] static std::vector<lease> take_all(pool& from) {
    std::vector<lease> all;
    while (lease one = from.try_acquire())
      all.push_back(std::move(one));
    return all;
  }
};

} // namespace vtr::quic::testing
