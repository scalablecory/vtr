#pragma once
#include <cstddef>
#include <cstdint>

namespace vtr {
// Byte ranges on the supported flat-address machines. Does not dereference
// pointers or form an overflowing end address. Empty ranges never overlap.
inline bool memory_overlaps(const void* a, std::size_t an, const void* b, std::size_t bn) noexcept {
  if (!an || !bn)
    return false;
  const auto x = reinterpret_cast<std::uintptr_t>(a), y = reinterpret_cast<std::uintptr_t>(b);
  return x <= y ? y - x < an : x - y < bn;
}
} // namespace vtr
