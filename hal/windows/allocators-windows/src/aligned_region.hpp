// Address space aligned to more than Windows' 64 KiB granularity, for both sources of this
// component. Private to it.
#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstddef>

namespace vtr::alloc::windows_detail {

inline constexpr std::size_t granularity = 64 << 10;
inline constexpr std::size_t largest = std::size_t{1} << 45; // past it, refused unasked

// `bytes` (whole pages) reserved and committed at a multiple of `align` (a power of two),
// or nullptr when the commit limit or the address space refuses. VirtualFree with
// MEM_RELEASE gives it back.
inline void* commit_aligned(std::size_t bytes, std::size_t align) noexcept {
  if (bytes > largest || align > largest)
    return nullptr;
  MEM_ADDRESS_REQUIREMENTS where{};
  where.Alignment = align > granularity ? align : 0; // 0: the granularity
  MEM_EXTENDED_PARAMETER parameter{};
  parameter.Type = MemExtendedParameterAddressRequirements;
  parameter.Pointer = &where;
  return ::VirtualAlloc2(nullptr, nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE,
                         &parameter, 1);
}

} // namespace vtr::alloc::windows_detail
