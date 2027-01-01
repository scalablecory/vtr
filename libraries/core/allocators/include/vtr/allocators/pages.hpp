// Page-granularity allocation, the first level of the allocator family (decision 0040).
//
// page_heap<Sync>: lock-free pages over one region, for platforms with no operating system.
//   - Tracked: allocate(n, align) takes a run of 2^o pages, o the "order" of the larger of
//     n and align, from that order's free stack, or fresh pages; deallocate(p, n, align)
//     pushes the run back on its order's stack. Every run is aligned to its own size (by
//     address), so a run of order o serves any alignment up to 2^o pages. Runs are never
//     split or merged: a run freed at one order serves only that order.
//   - Untracked: allocate_untracked(n, align) takes fresh pages only, with no record kept;
//     the memory is never given back.
//   Fresh pages come from a bump index advanced by compare-and-swap. The pages skipped to
//   reach an alignment are not lost: they are cut into runs aligned to their sizes and
//   pushed on the free stacks of those orders.
//   Each free stack is a Treiber stack whose head packs a page index with a version tag,
//   so a pop that read a stale `next` fails its compare-and-swap instead of corrupting the
//   stack (ABA). The links live in a side table at the start of the region, one 32-bit
//   word per page, not in the pages: nothing here reads or writes memory a caller owns.
//   Memory ordering: a push stores the run's link, then publishes the head with release;
//   a pop loads the head with acquire before it reads the link. A pop whose link was
//   stale has a stale tag too (every push and pop increments it) and retries.
//   The tag is 32 bits on 64-bit targets; on 32-bit targets the index takes 20 bits (4 GiB
//   of pages) and the tag 12, so an ABA needs a thread stalled inside a pop while exactly
//   a multiple of 4096 pushes and pops complete on that order.
//
// The singletons:
//   pages            tracked; deallocate returns the memory to the system
//   untracked_pages  allocation only; for the default pool's per-CPU states, which live
//                    as long as the program
//   pages_provider   the tracked pages as a memory_provider (a DMA ring, a display's cells)
// "The system" is `system_page_heap()` (decision 0113 item 5):
//   - VTR_ALLOC_PAGE_CHUNK_BYTES above 0 (the UEFI, kernel-board and hosted builds): a
//     chunk_page_heap (chunk_heap.hpp) over the system page source, two functions declared
//     below that the build defines once: each such platform over its memory provider,
//     hosted `allocators-hosted` over mmap (cmake/ links it into every hosted executable).
//     It takes chunks as it needs them and gives wholly free ones back with one spare.
//   - 0 (the builds with no MMU): a page_heap over one region the platform gives it at
//     start (install_system_pages) before anything allocates; it never grows.
//   - Hosted under AddressSanitizer or ThreadSanitizer, while VTR_ALLOC_SANITIZERS_TAKE_NEW
//     is 1: aligned ::operator new and delete, so the sanitizers see every run.
// Synchronized when hosted or VTR_ALLOC_MAX_CPUS > 1; otherwise no atomic instruction.
// Pages are always at least page aligned. Where there are none left, the program ends with
// "out of memory: page heap" and the bytes of the run (allocator.hpp).
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/core/panic.hpp>
#if VTR_ALLOC_PAGE_CHUNK_BYTES > 0 // chunk_heap.hpp is for 64-bit targets
#include <vtr/allocators/chunk_heap.hpp>
#endif

// The hosted page source under a sanitizer, the one switch for decision 0113's open
// question F3: 1 takes each run from ::operator new under AddressSanitizer (and so
// LeakSanitizer) or ThreadSanitizer; 0 gives those presets the chunked heap over mmap, as
// every other hosted build.
#ifndef VTR_ALLOC_SANITIZERS_TAKE_NEW
#define VTR_ALLOC_SANITIZERS_TAKE_NEW 1
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define VTR_ALLOC_SANITIZED_ 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define VTR_ALLOC_SANITIZED_ 1
#endif
#endif
#if __STDC_HOSTED__ && VTR_ALLOC_SANITIZERS_TAKE_NEW && defined(VTR_ALLOC_SANITIZED_)
#define VTR_ALLOC_PAGES_FROM_NEW 1
#else
#define VTR_ALLOC_PAGES_FROM_NEW 0
#endif

namespace vtr::alloc {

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
  // Runs of 1 to 2^(orders-1) pages are tracked; for larger ones there is never memory.
  static constexpr unsigned orders = sizeof(word) == 8 ? 32 : 20;

  constexpr page_heap() noexcept = default; // empty: no memory until init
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

  // Tracked: a run of 2^order_of(n, align) pages aligned to its size.
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    VTR_ASSERT(valid_alignment(align));
    return allocate_order(order_of(n, align));
  }
  void deallocate(void* p, std::size_t n, std::size_t align = natural) noexcept {
    deallocate_order(p, order_of(n, align));
  }

  // The same, with the order computed by the caller (at compile time: pages::allocate<>).
  void* allocate_order(unsigned o) noexcept {
    if (o < orders) {
      const word i = pop(o);
      if (i != no_page)
        return page(i);
      const std::size_t run = std::size_t{1} << o;
      const word f = fresh(run, run);
      if (f != no_page)
        return page(f);
    }
    out_of_memory("page heap", page_order_bytes(o));
  }
  void deallocate_order(void* p, unsigned o) noexcept {
    if (!p)
      return;
    const auto off = static_cast<std::size_t>(static_cast<std::byte*>(p) - base_);
    VTR_ASSERT(p >= base_ && off / page_bytes < pages_ && off % page_bytes == 0 && o < orders);
    push(o, off / page_bytes);
  }

  // Untracked: ceil(n / page) fresh pages aligned to `align` (a power of two; at least a
  // page).
  void* allocate_untracked(std::size_t n, std::size_t align = page_bytes) noexcept {
    VTR_ASSERT(valid_alignment(align));
    if (n == 0)
      n = 1;
    if (n <= max_pages * page_bytes) {
      const std::size_t count = (n + page_bytes - 1) / page_bytes;
      const std::size_t align_pages = align <= page_bytes ? 1 : align / page_bytes;
      const word f = fresh(count, align_pages);
      if (f != no_page)
        return page(f);
    }
    out_of_memory("page heap", n);
  }

  [[nodiscard]] static constexpr std::size_t page_size() noexcept { return page_bytes; }
  [[nodiscard]] std::size_t capacity_pages() const noexcept { return pages_; }
  // Pages taken from the region so far (tracked runs, untracked memory, and the pages
  // skipped for alignment, which went to the free stacks).
  [[nodiscard]] std::size_t fresh_pages() const noexcept {
    return next_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] bool contains(const void* p) const noexcept {
    return p >= base_ && p < base_ + pages_ * page_bytes;
  }

  // The order of a tracked request: the smallest o with 2^o pages holding n bytes and
  // aligned to `align`.
  static constexpr unsigned order_of(std::size_t n, std::size_t align = natural) noexcept {
    return page_order(n, align);
  }

private:
  using link = typename Sync::template atomic<std::uint32_t>;

  static constexpr word tag_one = word{1} << index_bits;

  [[nodiscard]] std::byte* page(word i) const noexcept { return base_ + i * page_bytes; }
  [[nodiscard]] std::uintptr_t page_number(std::size_t i) const noexcept {
    return reinterpret_cast<std::uintptr_t>(base_) / page_bytes + i;
  }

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
  // itself is only page aligned, so the alignment is computed on addresses). The pages
  // skipped to get there go to the free stacks.
  word fresh(std::size_t count, std::size_t align_pages) noexcept {
    std::size_t cur = next_.load(std::memory_order_relaxed);
    for (;;) {
      const std::size_t start =
          align_pages > 1 ? cur + ((align_pages - page_number(cur) % align_pages) % align_pages)
                          : cur;
      if (start > pages_ || count > pages_ - start)
        return no_page;
      if (next_.compare_exchange_weak(cur, start + count, std::memory_order_relaxed,
                                      std::memory_order_relaxed)) {
        recycle(cur, start);
        return static_cast<word>(start);
      }
    }
  }

  // Pages [i, end), which no one holds, cut into runs aligned to their sizes and pushed
  // on their orders' stacks.
  void recycle(std::size_t i, std::size_t end) noexcept {
    while (i < end) {
      const std::uintptr_t number = page_number(i);
      unsigned k = number == 0 ? orders - 1 : static_cast<unsigned>(std::countr_zero(number));
      const auto fit = static_cast<unsigned>(std::bit_width(end - i) - 1); // 2^fit <= end - i
      if (k > fit)
        k = fit;
      if (k > orders - 1)
        k = orders - 1;
      push(k, i);
      i += std::size_t{1} << k;
    }
  }

  link* links_ = nullptr;
  std::byte* base_ = nullptr;
  std::size_t pages_ = 0;
  typename Sync::template atomic<std::size_t> next_{0};
  typename Sync::template atomic<word> heads_[orders]{};
};

// The system page source (decision 0113 item 5), defined once in a program: by each
// platform whose VTR_ALLOC_PAGE_CHUNK_BYTES is above 0, over its memory provider, and
// hosted by `allocators-hosted`, over mmap. A chunk_source's contract (chunk_heap.hpp):
// take_system_chunks returns `bytes` (a multiple of the chunk) aligned to `align` (a power
// of two, at least a chunk) or nullptr when the system has none; give_system_chunks takes
// back what it returned, whole, or one chunk of it, and leaves the chunk readable. Called
// only by the system page heap, under its lock: neither needs a lock of its own.
void* take_system_chunks(std::size_t bytes, std::size_t align) noexcept;
void give_system_chunks(void* chunks, std::size_t bytes) noexcept;
// Hosted programs only: the third one, a cooling_source's (chunk_heap.hpp). It takes the memory
// of free pages back, and they stay usable, with zeros in them or what was there before: who
// takes a run finds anything in it, as in one that was never cooled. It may do nothing. Called
// without the lock.
void cool_system_pages(void* pages, std::size_t bytes) noexcept;

// The system page source as a chunk_source.
struct system_chunks {
  static void* take(std::size_t bytes, std::size_t align) noexcept {
    return take_system_chunks(bytes, align);
  }
  static void give(void* chunks, std::size_t bytes) noexcept { give_system_chunks(chunks, bytes); }
#if __STDC_HOSTED__ // in an image nobody else could use the memory
  static void cool(void* pages, std::size_t bytes) noexcept { cool_system_pages(pages, bytes); }
#endif
};

#if !VTR_ALLOC_PAGES_FROM_NEW
// The system pages: constant-initialized, so no static constructor runs. Unsynchronized
// in a freestanding build with one CPU (VTR_ALLOC_MAX_CPUS 1): no atomic instruction in a
// single-CPU image; not safe from an interrupt handler, as the default pool is not.
using system_page_sync =
    std::conditional_t<(__STDC_HOSTED__ || VTR_ALLOC_MAX_CPUS > 1), concurrent, local>;
#if VTR_ALLOC_PAGE_CHUNK_BYTES > 0
using system_page_heap_type =
    chunk_page_heap<system_page_sync, system_chunks, VTR_ALLOC_PAGE_CHUNK_BYTES>;
#else
static_assert(!__STDC_HOSTED__, "hosted pages grow: VTR_ALLOC_PAGE_CHUNK_BYTES above 0");
using system_page_heap_type = page_heap<system_page_sync>;
#endif
inline system_page_heap_type& system_page_heap() noexcept {
  constinit static system_page_heap_type heap;
  return heap;
}
#if VTR_ALLOC_PAGE_CHUNK_BYTES > 0
// The system pages' chunks: taken, held by callers, free (chunk_page_heap::gauge, which
// says what it leaves out and when it is exact). Not under the sanitizers' ::operator new,
// nor with one region (VTR_ALLOC_PAGE_CHUNK_BYTES 0).
inline page_gauge system_pages_gauge() noexcept { return system_page_heap().gauge(); }
#endif
#if VTR_ALLOC_PAGE_CHUNK_BYTES == 0
// Gives the single-region system pages their memory: once, at start, before any
// allocation (and before other cores start).
inline void install_system_pages(std::span<std::byte> region) noexcept {
  system_page_heap().init(region);
}
#endif
#endif

// Tracked pages: a thread-safe singleton. Sizes round up to pages (and, but from
// ::operator new, to a power-of-two number of pages); deallocate takes the size and
// alignment given to allocate.
struct pages {
  [[nodiscard]] static constexpr std::size_t page_size() noexcept { return page_bytes; }
  static void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    VTR_ASSERT(valid_alignment(align));
    if (n > max_request || align > max_request) [[unlikely]]
      out_of_memory("page heap", n > align ? n : align);
#if VTR_ALLOC_PAGES_FROM_NEW
    return from_new(round(n), page_align(align));
#else
    return system_page_heap().allocate(n, align);
#endif
  }
  static void deallocate(void* p, std::size_t n, std::size_t align = natural) noexcept {
    if (!p)
      return;
#if VTR_ALLOC_PAGES_FROM_NEW
    ::operator delete(p, round(n), std::align_val_t{page_align(align)});
#else
    system_page_heap().deallocate(p, n, align);
#endif
  }
  template <std::size_t Size, std::size_t Align = natural>
  static void* allocate() noexcept {
    static_assert(valid_alignment(Align));
    static_assert(Size <= max_request && Align <= max_request);
#if VTR_ALLOC_PAGES_FROM_NEW
    return from_new(round(Size), page_align(Align));
#else
    constexpr unsigned o = page_order(Size, Align);
    return system_page_heap().allocate_order(o);
#endif
  }
  template <std::size_t Size, std::size_t Align = natural>
  static void deallocate(void* p) noexcept {
    static_assert(valid_alignment(Align));
    if (!p)
      return;
#if VTR_ALLOC_PAGES_FROM_NEW
    ::operator delete(p, round(Size), std::align_val_t{page_align(Align)});
#else
    constexpr unsigned o = page_order(Size, Align);
    system_page_heap().deallocate_order(p, o);
#endif
  }
  friend constexpr bool operator==(pages, pages) noexcept { return true; }

private:
  friend struct untracked_pages;
#if VTR_ALLOC_PAGES_FROM_NEW
  static void* from_new(std::size_t bytes, std::size_t align) noexcept {
    void* const run = ::operator new(bytes, std::align_val_t{align}, std::nothrow);
    if (run == nullptr)
      out_of_memory("page heap", bytes);
    return run;
  }
#endif
  static constexpr std::size_t round(std::size_t n) noexcept {
    return n == 0 ? page_bytes : align_up(n, page_bytes);
  }
  static constexpr std::size_t page_align(std::size_t a) noexcept {
    return a < page_bytes ? page_bytes : a;
  }
};

// Untracked pages: a thread-safe singleton that cannot deallocate. `align` is a power of
// two; pages are always at least page aligned.
struct untracked_pages {
  [[nodiscard]] static constexpr std::size_t page_size() noexcept { return page_bytes; }
  static void* allocate(std::size_t n, std::size_t align = page_bytes) noexcept {
    VTR_ASSERT(valid_alignment(align));
    if (n > max_request || align > max_request) [[unlikely]]
      out_of_memory("page heap", n > align ? n : align);
    if (align < page_bytes)
      align = page_bytes;
#if VTR_ALLOC_PAGES_FROM_NEW
    // Never deleted: the per-CPU state that holds these keeps them reachable.
    return pages::from_new(pages::round(n), align);
#else
    return system_page_heap().allocate_untracked(n, align);
#endif
  }
};

// The tracked pages as a memory_provider (decision 0014's interface): for memory smaller
// than the platform provider's chunk that a caller takes from a provider, such as a
// device's DMA ring or a display's cells, so it takes a run of pages rather than a whole
// chunk. On a no-OS host the pages are identity mapped and a run is contiguous, as the
// platform provider's memory is. Errors, as values: bad_size and bad_alignment; where there is
// no memory the page heap ends the program. deallocate takes the span and alignment allocate
// was given.
struct pages_provider {
  static constexpr bool answers_when_out = false; // provider.hpp
  static std::expected<std::span<std::byte>, alloc_error> allocate(std::size_t bytes,
                                                                   std::size_t align) noexcept {
    if (bytes == 0)
      return std::unexpected(alloc_error::bad_size);
    if (!is_pow2(align))
      return std::unexpected(alloc_error::bad_alignment);
    return std::span<std::byte>(static_cast<std::byte*>(pages::allocate(bytes, align)), bytes);
  }
  static void deallocate(std::span<std::byte> run, std::size_t align) noexcept {
    pages::deallocate(run.data(), run.size(), align);
  }
  [[nodiscard]] static constexpr std::size_t page_size() noexcept { return page_bytes; }
};

static_assert(allocator<pages>);
static_assert(allocation_source<untracked_pages> && !allocator<untracked_pages>);
static_assert(memory_provider<pages_provider>);

} // namespace vtr::alloc
