// Page-granularity allocation, the first level of the allocator family (decision 0040).
//
// page_heap<Sync>: lock-free pages over one region, for platforms with no operating system.
//   - Tracked: allocate(n) rounds n up to a power-of-two number of pages (an "order") and
//     takes a run from that order's free stack, or fresh pages; deallocate(p, n) pushes
//     the run back on its order's stack. Runs are never split or merged: a run freed at
//     one order serves only that order.
//   - Untracked: allocate_untracked(n, align) takes fresh pages only, with no record kept;
//     the memory is never given back.
//   Fresh pages come from a bump index advanced by compare-and-swap. Each free stack is a
//   Treiber stack whose head packs a page index with a version tag, so a pop that read a
//   stale `next` fails its compare-and-swap instead of corrupting the stack (ABA). The
//   links live in a side table at the start of the region, one 32-bit word per page, not
//   in the pages: nothing here reads or writes memory a caller owns.
//   Memory ordering: a push stores the run's link, then publishes the head with release;
//   a pop loads the head with acquire before it reads the link. A pop whose link was
//   stale has a stale tag too (every push and pop increments it) and retries.
//   The tag is 32 bits on 64-bit targets; on 32-bit targets the index takes 20 bits (4 GiB
//   of pages) and the tag 12, so an ABA needs a thread stalled inside a pop while exactly
//   a multiple of 4096 pushes and pops complete on that order.
//
// The singletons:
//   pages            tracked; deallocate returns the memory to the system
//   untracked_pages  allocation only (allocate(n), allocate(n, align)); for the per-CPU
//                    allocators, whose memory lives as long as the program
// Hosted, "the system" is the C++ runtime: aligned ::operator new and delete (the hosted
// profile names no operating system API, and the sanitizers see every page). Freestanding,
// it is `system_page_heap()`, a page_heap the platform gives its memory to at start
// (install_system_pages) before anything allocates.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::alloc {

inline constexpr std::size_t page_bytes = 4096;

template <class Sync = concurrent>
class page_heap {
  using word = std::uintptr_t;
  static constexpr unsigned index_bits = sizeof(word) == 8 ? 32 : 20;
  static constexpr word index_mask = (word{1} << index_bits) - 1;
  // Heads and links hold a page index plus one, so zero (a heap never initialized, or the
  // end of a stack) is empty. no_page is what pop and fresh return for none.
  static constexpr word no_page = index_mask;
  static constexpr std::size_t max_pages = index_mask - 1;

public:
  // Runs of 1 to 2^(orders-1) pages are tracked; larger requests fail.
  static constexpr unsigned orders = sizeof(word) == 8 ? 32 : 20;

  constexpr page_heap() noexcept = default; // empty: every allocation fails until init
  explicit page_heap(std::span<std::byte> region) noexcept { init(region); }
  page_heap(const page_heap&) = delete;
  page_heap& operator=(const page_heap&) = delete;

  // Gives the heap its memory. Once, before any allocation, by one thread. A region too
  // small for one page after its side table leaves the heap empty.
  void init(std::span<std::byte> region) noexcept {
    VTR_ASSERT(pages_ == 0);
    const auto addr = reinterpret_cast<std::uintptr_t>(region.data());
    const std::uintptr_t first = align_up(addr, page_bytes);
    if (region.size() < first - addr + page_bytes)
      return;
    std::size_t total = (region.size() - (first - addr)) / page_bytes;
    if (total > max_pages)
      total = max_pages;
    // The side table takes the first pages: 4 bytes a page.
    const std::size_t table_pages = (total * sizeof(link) + page_bytes - 1) / page_bytes;
    if (total <= table_pages)
      return;
    links_ = new (reinterpret_cast<void*>(first)) link[total - table_pages];
    base_ = reinterpret_cast<std::byte*>(first + table_pages * page_bytes);
    pages_ = total - table_pages;
  }

  // Tracked: a run of 2^order(n) pages, page aligned, or nullptr.
  void* allocate(std::size_t n) noexcept {
    const unsigned o = order_of(n);
    if (o >= orders)
      return nullptr;
    const word i = pop(o);
    if (i != no_page)
      return base_ + i * page_bytes;
    const word f = fresh(std::size_t{1} << o, 1);
    return f == no_page ? nullptr : base_ + f * page_bytes;
  }

  void deallocate(void* p, std::size_t n) noexcept {
    if (!p)
      return;
    const unsigned o = order_of(n);
    const auto off = static_cast<std::size_t>(static_cast<std::byte*>(p) - base_);
    VTR_ASSERT(p >= base_ && off / page_bytes < pages_ && off % page_bytes == 0 && o < orders);
    push(o, off / page_bytes);
  }

  // Untracked: ceil(n / page) fresh pages aligned to `align` (a power of two; at least a
  // page), or nullptr. The pages skipped to reach the alignment are lost.
  void* allocate_untracked(std::size_t n, std::size_t align = page_bytes) noexcept {
    if (n == 0)
      n = 1;
    if (!is_pow2(align))
      return nullptr;
    const std::size_t count = (n + page_bytes - 1) / page_bytes;
    // The alignment is of addresses: base_ is page aligned, not `align` aligned.
    const std::size_t align_pages = align <= page_bytes ? 1 : align / page_bytes;
    const word f = fresh(count, align_pages);
    return f == no_page ? nullptr : base_ + f * page_bytes;
  }

  [[nodiscard]] static constexpr std::size_t page_size() noexcept { return page_bytes; }
  [[nodiscard]] std::size_t capacity_pages() const noexcept { return pages_; }
  // Pages taken from the region so far (tracked runs and untracked memory, both).
  [[nodiscard]] std::size_t fresh_pages() const noexcept {
    return next_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] bool contains(const void* p) const noexcept {
    return p >= base_ && p < base_ + pages_ * page_bytes;
  }

  static constexpr unsigned order_of(std::size_t n) noexcept {
    const std::size_t count = n == 0 ? 1 : (n - 1) / page_bytes + 1;
    return static_cast<unsigned>(std::bit_width(count - 1));
  }

private:
  using link = typename Sync::template atomic<std::uint32_t>;

  static constexpr word tag_one = word{1} << index_bits;

  word pop(unsigned o) noexcept {
    word h = heads_[o].load(std::memory_order_acquire);
    for (;;) {
      const word top = h & index_mask; // index + 1
      if (top == 0)
        return no_page;
      // May be stale (another thread popped the run and pushed it again); then the tag
      // differs and the compare-and-swap fails.
      const word next = links_[top - 1].load(std::memory_order_relaxed);
      const word desired = ((h & ~index_mask) + tag_one) | next;
      if (heads_[o].compare_exchange_weak(h, desired, std::memory_order_acquire,
                                          std::memory_order_acquire))
        return top - 1;
    }
  }

  void push(unsigned o, std::size_t i) noexcept {
    word h = heads_[o].load(std::memory_order_relaxed);
    for (;;) {
      links_[i].store(static_cast<std::uint32_t>(h & index_mask), std::memory_order_relaxed);
      const word desired = ((h & ~index_mask) + tag_one) | static_cast<word>(i + 1);
      if (heads_[o].compare_exchange_weak(h, desired, std::memory_order_release,
                                          std::memory_order_relaxed))
        return;
    }
  }

  // `count` fresh pages whose first address is a multiple of `align_pages` pages (base_
  // itself is only page aligned, so the alignment is computed on addresses).
  word fresh(std::size_t count, std::size_t align_pages) noexcept {
    std::size_t cur = next_.load(std::memory_order_relaxed);
    for (;;) {
      std::size_t start = cur;
      if (align_pages > 1) {
        const auto a = reinterpret_cast<std::uintptr_t>(base_) + cur * page_bytes;
        start = cur + (align_up(a, align_pages * page_bytes) - a) / page_bytes;
      }
      if (start > pages_ || count > pages_ - start)
        return no_page;
      if (next_.compare_exchange_weak(cur, start + count, std::memory_order_relaxed,
                                      std::memory_order_relaxed))
        return static_cast<word>(start);
    }
  }

  link* links_ = nullptr;
  std::byte* base_ = nullptr;
  std::size_t pages_ = 0;
  typename Sync::template atomic<std::size_t> next_{0};
  typename Sync::template atomic<word> heads_[orders]{};
};

#if !__STDC_HOSTED__
// The freestanding system pages. The platform gives them memory once, at start, before any
// allocation (and before other cores start); constant-initialized, so no static
// constructor runs.
inline page_heap<concurrent>& system_page_heap() noexcept {
  constinit static page_heap<concurrent> heap;
  return heap;
}
inline void install_system_pages(std::span<std::byte> region) noexcept {
  system_page_heap().init(region);
}
#endif

// Tracked pages: a thread-safe singleton. Sizes round up to pages (and, freestanding, to
// a power-of-two number of pages); deallocate takes the size given to allocate.
struct pages {
  [[nodiscard]] static constexpr std::size_t page_size() noexcept { return page_bytes; }
  static void* allocate(std::size_t n) noexcept {
#if __STDC_HOSTED__
    return ::operator new(round(n), std::align_val_t{page_bytes}, std::nothrow);
#else
    return system_page_heap().allocate(n);
#endif
  }
  static void deallocate(void* p, std::size_t n) noexcept {
    if (!p)
      return;
#if __STDC_HOSTED__
    ::operator delete(p, round(n), std::align_val_t{page_bytes});
#else
    system_page_heap().deallocate(p, n);
#endif
  }
  friend constexpr bool operator==(pages, pages) noexcept { return true; }

private:
  static constexpr std::size_t round(std::size_t n) noexcept {
    return n == 0 ? page_bytes : align_up(n, page_bytes);
  }
};

// Untracked pages: a thread-safe singleton that cannot deallocate. `align` is a power of
// two; pages are always at least page aligned.
struct untracked_pages {
  [[nodiscard]] static constexpr std::size_t page_size() noexcept { return page_bytes; }
  static void* allocate(std::size_t n) noexcept { return allocate(n, page_bytes); }
  static void* allocate(std::size_t n, std::size_t align) noexcept {
    if (!is_pow2(align))
      return nullptr;
    if (align < page_bytes)
      align = page_bytes;
#if __STDC_HOSTED__
    // Never deleted: the per-CPU state that holds these keeps them reachable.
    return ::operator new(n == 0 ? page_bytes : align_up(n, page_bytes), std::align_val_t{align},
                          std::nothrow);
#else
    return system_page_heap().allocate_untracked(n, align);
#endif
  }
};

static_assert(allocator<pages>);
static_assert(allocation_source<untracked_pages> && !allocator<untracked_pages>);

} // namespace vtr::alloc
