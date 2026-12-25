// One array of the program's own as the pages of a heap (heap_over.hpp), for a board that has
// memory and nobody who hands it out:
//
//   alignas(2 << 20) std::byte memory[64 << 20];
//   using heap = vtr::gheap::heap_over<vtr::gheap::pages_in<memory>, my_random_source>;
//
// It hands out runs of 2 MiB, a segment of the heap, and joins neighbours that came back, so
// that a round of large blocks finds the room of the last one. (alloc::span_provider keeps no
// table and joins nothing: a heap over it is refused memory that is free.) What is smaller, the
// heap's own tables, shares one such run.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/allocators/provider.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::gheap {

// A memory_provider over `Memory`, an array of std::byte with static storage. Its ends are cut
// to whole runs: align it to RunBytes to lose nothing. Fewer than two whole runs panic at the
// first allocation. One of more than half a run takes whole runs, and what it leaves of them
// is in no count of the heap's. `RunBytes` is the segment of the heap's
// policy, or a multiple of it; a byte is kept for each run. Not thread-safe: one owner, which
// the heap is. Two objects would hand out the same bytes, so name it in one heap only.
template <auto& Memory, std::size_t RunBytes = std::size_t{2} << 20>
class pages_in {
  static_assert(alloc::is_pow2(RunBytes) && RunBytes >= 4096);
  static constexpr std::size_t runs = sizeof(Memory) / RunBytes;
  static_assert(runs >= 2, "a heap needs at least a run for its tables and one for blocks");

public:
  // bad_size for 0, bad_alignment for no power of two, out_of_memory when no room is long
  // enough. Below a run, and aligned to a page at most, from the run that such share.
  std::expected<std::span<std::byte>, alloc::alloc_error> allocate(std::size_t bytes,
                                                                   std::size_t align) noexcept {
    if (bytes == 0)
      return std::unexpected(alloc::alloc_error::bad_size);
    if (!alloc::is_pow2(align))
      return std::unexpected(alloc::alloc_error::bad_alignment);
    if (bytes < RunBytes && align <= page_size()) {
      if (small_.capacity() == 0)
        if (const auto shared = take(RunBytes, RunBytes))
          small_ = alloc::span_provider(*shared, page_size(), page_size());
      if (const auto part = small_.allocate(bytes, align))
        return part;
    }
    return take(bytes, align);
  }
  // `memory` is an allocation of this provider, or a piece of one that starts and ends with
  // a run (a page, below a run). A run that is not out panics.
  void deallocate(std::span<std::byte> memory, std::size_t align) noexcept {
    if (small_.contains(memory))
      return small_.deallocate(memory, align);
    const std::uintptr_t offset = reinterpret_cast<std::uintptr_t>(memory.data()) - first();
    VTR_ASSERT(offset % RunBytes == 0 && offset / RunBytes < runs);
    const std::size_t from = offset / RunBytes;
    const std::size_t count = runs_for(memory.size());
    VTR_ASSERT(count <= runs - from);
    for (std::size_t i = from; i < from + count; ++i) {
      VTR_ASSERT(out_[i]);
      out_[i] = false;
    }
  }
  [[nodiscard]] static constexpr std::size_t page_size() noexcept { return 4096; }

private:
  static std::uintptr_t first() noexcept {
    return alloc::align_up(reinterpret_cast<std::uintptr_t>(&Memory[0]), RunBytes);
  }
  // How many whole runs lie between the cut ends.
  static std::size_t usable() noexcept {
    const std::uintptr_t begin = reinterpret_cast<std::uintptr_t>(&Memory[0]);
    return (begin + sizeof(Memory) - first()) / RunBytes;
  }
  static constexpr std::size_t runs_for(std::size_t bytes) noexcept {
    return (bytes - 1) / RunBytes + 1;
  }

  // The first room of enough runs in a row, from the lowest address.
  std::expected<std::span<std::byte>, alloc::alloc_error> take(std::size_t bytes,
                                                               std::size_t align) noexcept {
    VTR_ASSERT(usable() >= 2); // the array lies askew, and the cuts left no heap
    const std::size_t count = runs_for(bytes);
    std::size_t row = 0;
    for (std::size_t i = 0; i < usable(); ++i) {
      if (out_[i] || (row == 0 && (first() + i * RunBytes) % align != 0)) {
        row = 0;
        continue;
      }
      if (++row < count)
        continue;
      const std::size_t from = i + 1 - count;
      for (std::size_t taken = from; taken <= i; ++taken)
        out_[taken] = true;
      auto* const base = reinterpret_cast<std::byte*>(&Memory[0]);
      return std::span(base + (first() - reinterpret_cast<std::uintptr_t>(base)) + from * RunBytes,
                       bytes);
    }
    return std::unexpected(alloc::alloc_error::out_of_memory);
  }

  std::array<bool, runs> out_{}; // whether each run is handed out
  alloc::span_provider small_;   // over the run that small requests share, once there is one
};

} // namespace vtr::gheap
