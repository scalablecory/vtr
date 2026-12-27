// A buffer for a read in the ring whose owner may go before the read ends: it belongs to the lease
// alone, and goes with that.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <vtr/buffer/lease.hpp>

namespace vtr::desk::detail {

// Empty without memory.
inline lease own_room(std::uint32_t bytes) noexcept {
  auto* const storage = new (std::nothrow) std::byte[bytes];
  if (storage == nullptr)
    return {};
  return {storage, bytes, [](void*, std::byte* its) noexcept { delete[] its; }, nullptr};
}

} // namespace vtr::desk::detail
