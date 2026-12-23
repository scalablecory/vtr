// Hosted memory provider: private committed memory (Windows, VirtualAlloc2). Separate
// target so portable consumers never link OS code (decision 0009). It is the counterpart of
// allocators-hosted's mmap_provider, with one difference that callers see: Windows charges
// memory against the system's commit limit when it is allocated, not when it is touched, so
// a region that does not fit is refused here and never at a later write.
#pragma once

#include <vtr/allocators/provider.hpp>

namespace vtr::alloc {

// Reserves and commits each allocation. Not thread-safe: one owner.
class virtual_provider {
public:
  // Zeroed memory aligned to `align` (a power of two; at least the 64 KiB granularity of
  // Windows' address space). bad_size for 0, bad_alignment for no power of two,
  // out_of_memory when the commit limit or the address space refuses.
  std::expected<std::span<std::byte>, alloc_error> allocate(std::size_t bytes,
                                                            std::size_t align) noexcept;
  // `region` is an allocation of this provider, or a piece of one that starts on a page. The
  // memory goes back at once; the addresses of an allocation returned in pieces go back
  // with its last piece, since Windows releases only whole ones. Memory that is not in
  // use panics, so a second free does too.
  void deallocate(std::span<std::byte> region, std::size_t align) noexcept;
  [[nodiscard]] std::size_t page_size() const noexcept;
  [[nodiscard]] std::size_t mapped_bytes() const noexcept { return mapped_; }

private:
  std::size_t mapped_ = 0; // bytes committed and not yet released
};

static_assert(memory_provider<virtual_provider>);

} // namespace vtr::alloc
