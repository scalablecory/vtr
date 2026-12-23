// The general heap's sizes (decision 0205 item 7): how large a segment and a page of it are,
// the classes blocks come in, and how many pages a run of each class takes.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/paging.hpp>
#include <vtr/allocators/pool.hpp>

namespace vtr::gheap {

// A segment and its pages, in bytes: powers of two, 8 to 32 pages a segment.
struct heap_shape {
  std::size_t segment_bytes;
  std::size_t page_bytes;
};
// One segment is one huge page.
inline constexpr heap_shape huge_page_shape{.segment_bytes = alloc::huge_page_2m,
                                            .page_bytes = std::size_t{64} << 10};
// For targets with no paging and little memory (Cortex-M, RV32).
inline constexpr heap_shape small_shape{.segment_bytes = std::size_t{64} << 10,
                                        .page_bytes = std::size_t{4} << 10};
// This build's: the small one where the system pages are one region that never grows.
inline constexpr heap_shape build_shape =
    VTR_ALLOC_PAGE_CHUNK_BYTES > 0 ? huge_page_shape : small_shape;

// The classes of blocks: alloc::buckets' formula (16-byte steps to 128 bytes, then four a
// power of two) carried on to half a segment. A larger request is not a class's.
template <heap_shape Shape>
struct size_classes {
  static_assert(alloc::is_pow2(Shape.segment_bytes) && alloc::is_pow2(Shape.page_bytes));
  // The segment's pages; the first holds its header, so runs come from the others.
  static constexpr std::size_t pages = Shape.segment_bytes / Shape.page_bytes;
  static_assert(pages >= 8 && pages <= 32, "a segment's pages are the bits of a 32-bit word");

  static constexpr std::size_t largest = Shape.segment_bytes / 2;
  static constexpr std::size_t count = alloc::buckets::index(largest) + 1;

  static constexpr std::size_t block_bytes(std::size_t cls) noexcept {
    return alloc::buckets::size(cls);
  }
  // What every block of the class is aligned to: its size's lowest set bit, a page at most.
  static constexpr std::size_t block_align(std::size_t cls) noexcept {
    const std::size_t size = block_bytes(cls), low = size & (~size + 1);
    return low < Shape.page_bytes ? low : Shape.page_bytes;
  }
  // Whether a class serves this request; `align` as alloc::allocator takes it, and valid.
  static constexpr bool serves(std::size_t bytes, std::size_t align) noexcept {
    return bytes <= largest && (align == alloc::natural || align <= Shape.page_bytes);
  }
  // Whether small_class has the class: most requests, and all of them served.
  static constexpr bool is_small(std::size_t bytes, std::size_t align) noexcept {
    return bytes <= small_bytes && align <= alloc::alignment;
  }
  // class_of for those, by a look at a table.
  VTR_ALLOC_FORCE_INLINE static constexpr std::size_t small_class(std::size_t bytes,
                                                                  std::size_t align) noexcept {
    return small_table[align == alloc::natural][(bytes + alloc::alignment - 1) / alloc::alignment];
  }
  // The smallest class that serves it.
  static constexpr std::size_t class_of(std::size_t bytes, std::size_t align) noexcept {
    const std::size_t aligned = alloc::resolve_alignment(bytes, align);
    std::size_t cls = alloc::buckets::index(bytes < aligned ? aligned : bytes);
    if (aligned > alloc::alignment)
      while (block_align(cls) < aligned)
        ++cls;
    return cls;
  }

  // Pages in a run of the class: the fewest that leave at most an eighth of the run unused.
  static constexpr std::size_t run_pages(std::size_t cls) noexcept { return run_table[cls]; }
  static constexpr std::uint32_t run_capacity(std::size_t cls) noexcept {
    return static_cast<std::uint32_t>(run_pages(cls) * Shape.page_bytes / block_bytes(cls));
  }

  // Whether a block of the class starts `offset` bytes into its run (below 2^32), without a
  // division: a multiple of the size times the size's rounded-up inverse is a small number
  // modulo 2^64, and nothing else is (Lemire, Kaser, Kurz, "Faster remainder by direct
  // computation", 2019).
  static constexpr bool starts_block(std::size_t cls, std::size_t offset) noexcept {
    return offset * inverse_table[cls] <= inverse_table[cls] - 1;
  }

private:
  static constexpr std::array<std::uint64_t, count> inverse_table = [] {
    std::array<std::uint64_t, count> table{};
    for (std::size_t cls = 0; cls < count; ++cls)
      table[cls] = UINT64_MAX / block_bytes(cls) + 1;
    return table;
  }();
  static constexpr std::array<std::uint8_t, count> run_table = [] {
    std::array<std::uint8_t, count> table{};
    for (std::size_t cls = 0; cls < count; ++cls) {
      std::size_t run = 1;
      while (run * Shape.page_bytes < block_bytes(cls) ||
             run * Shape.page_bytes % block_bytes(cls) > run * Shape.page_bytes / 8)
        ++run;
      table[cls] = static_cast<std::uint8_t>(run);
    }
    return table;
  }();
  static_assert(run_table[count - 1] < pages);
  // The class of each 16-byte step up to small_bytes: aligned as malloc does, then naturally.
  static constexpr std::size_t small_bytes = 2048;
  static constexpr auto small_table = [] {
    std::array<std::array<std::uint8_t, small_bytes / alloc::alignment + 1>, 2> table{};
    for (const std::size_t natural : {std::size_t{0}, std::size_t{1}})
      for (std::size_t step = 0; step < table[natural].size(); ++step)
        table[natural][step] = static_cast<std::uint8_t>(
            class_of(step * alloc::alignment, natural != 0 ? alloc::natural : alloc::alignment));
    return table;
  }();
};

} // namespace vtr::gheap
