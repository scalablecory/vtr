// A segment of the general heap (decision 0205 item 7): memory aligned to its own size, cut
// into pages. The first page holds this header, so a block's segment is its address masked,
// and no block starts a segment. The other pages are handed out in runs, one size class a run.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <new>
#include <vtr/gheap/classes.hpp>
#include <vtr/gheap/page.hpp>

namespace vtr::gheap {

// One run of pages holding blocks of one class: its descriptor, and where the owning heap
// keeps it. The heap's alone but for the page's own remote side.
template <class Sync, class Hardening>
struct page_slot {
  [[no_unique_address]] block_page<Sync, Hardening> page; // the rest goes in its padding
  page_slot* next = nullptr; // neighbours in the list of its class the run is on
  page_slot* previous = nullptr;
  std::uint8_t size_class;
  std::uint8_t run;  // its pages
  bool full = false; // every block was out when last looked at: not on the available list
  bool idle = false; // no block out at the heap's last sweep either
};

// The segment's header, built by the heap that takes the segment and owned by it for as long
// as it holds one. Other cores read `owner` and the parts that concern a block they hold.
template <class Sync, class Hardening, heap_shape Shape>
struct segment {
  using classes = size_classes<Shape>;
  using slot = page_slot<Sync, Hardening>;
  static constexpr std::size_t pages = classes::pages;
  // The pages a run can be in: all but the header's.
  static constexpr std::uint32_t every_page =
      static_cast<std::uint32_t>((std::uint64_t{1} << pages) - 2);

  explicit segment(heap_id<Sync> heap) noexcept : owner(heap) {}
  segment(const segment&) = delete;
  segment& operator=(const segment&) = delete;
  ~segment() = default;

  static segment* of(const void* block) noexcept {
    return reinterpret_cast<segment*>(reinterpret_cast<std::uintptr_t>(block) &
                                      ~std::uintptr_t{Shape.segment_bytes - 1});
  }
  // The page an address in this segment is in.
  [[nodiscard]] std::size_t page_index(const void* block) const noexcept {
    return (reinterpret_cast<std::uintptr_t>(block) & (Shape.segment_bytes - 1)) / Shape.page_bytes;
  }
  [[nodiscard]] std::byte* page_address(std::size_t index) noexcept {
    return reinterpret_cast<std::byte*>(this) + index * Shape.page_bytes;
  }
  [[nodiscard]] std::byte* blocks_of(const slot& run) noexcept {
    return page_address(static_cast<std::size_t>(&run - slots));
  }

  // The pages in the longest run of free ones.
  [[nodiscard]] std::size_t longest_free() const noexcept {
    std::size_t length = 0;
    for (std::uint32_t left = free_pages; left != 0; left &= left >> 1)
      ++length;
    return length;
  }
  // The first page of the first free run of `run` pages, which must exist.
  [[nodiscard]] std::size_t find_free(std::size_t run) const noexcept {
    std::uint32_t starts = free_pages;
    for (std::size_t i = 1; i < run; ++i)
      starts &= starts >> 1;
    return static_cast<std::size_t>(std::countr_zero(starts));
  }
  static constexpr std::uint32_t mask_of(std::size_t first, std::size_t run) noexcept {
    return static_cast<std::uint32_t>(((std::uint64_t{1} << run) - 1) << first);
  }

  [[no_unique_address]] heap_id<Sync> owner;
  std::uint8_t first_page[pages] = {};   // each page's run's first page; 0: in no run
  std::uint32_t free_pages = every_page; // a bit a page
  std::uint32_t returned = 0;            // free pages the system took back (decommit)
  std::uint32_t longest = 0;             // longest_free(), which the heap files it under
  segment* next = nullptr;               // in the heap's list of its `longest`
  segment* previous = nullptr;
  segment* ring_next = nullptr; // in the ring of all the heap's segments
  segment* ring_previous = nullptr;
  union {
    slot slots[pages]; // a run's is its first page's, built when the run is taken
  };
};

} // namespace vtr::gheap
