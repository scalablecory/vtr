// Cache lines and a device's writes. A non-coherent dma_domain maintains whole lines: unmapping
// what a device wrote cleans and invalidates each line it touches. When such a line also holds
// bytes of someone else, a CPU write to those makes the line dirty, and its write-back puts the
// CPU's stale copy of the device's bytes over what the device wrote: the transfer reports
// success with bytes lost. So a driver over a non-coherent domain gives the device only
// destinations for which owns_dma_lines() holds, and refuses or copies the rest.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/machine.hpp>

namespace vtr::machine {

// The cache line of every CPU here whose devices are not coherent (Cortex-A: 64 bytes).
inline constexpr std::size_t dma_line_bytes = 64;

// Whether the device may write `bytes` bytes at `offset` from the start of buffer's data: the
// bytes that complete the first and the last cache line belong to the lease (its headroom,
// data and tailroom), so nobody else writes them meanwhile. The write must lie inside the
// lease. Always true for a coherent domain.
template <dma_domain Domain>
[[nodiscard]] bool owns_dma_lines(const lease& buffer, std::size_t offset,
                                  std::size_t bytes) noexcept {
  if constexpr (Domain::coherent) {
    return true;
  } else {
    const auto first = reinterpret_cast<std::uintptr_t>(buffer.bytes().data()) + offset;
    const std::uintptr_t before = first % dma_line_bytes,
                         after = (0 - (first + bytes)) % dma_line_bytes;
    return before <= buffer.headroom() + offset &&
           offset + bytes + after <= std::size_t{buffer.size()} + buffer.tailroom();
  }
}

} // namespace vtr::machine
