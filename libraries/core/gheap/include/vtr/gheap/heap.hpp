// The general heap (decision 0205): blocks of any size and lifetime, freed without their size
// if the caller does not know it, from any thread. An allocator of the family
// (<vtr/allocators/allocator.hpp>), so create<T>, the standard adapter and the pmr one work
// over it. system_heap.hpp has the one a program shares, a heap a thread or core; this is one
// such heap, over a segment_store (store.hpp) that they share.
//
// A request up to half a segment is served from a page of its size class, in one of the
// heap's segments; a larger one, or one aligned beyond a page, by the store. An allocation
// pops the list of its class's first page. When that is empty the slow path, in order: hands
// over this heap's chain of remote frees; takes back what other heaps freed to that page, then
// to a few pages that were full; takes pages in the segment with the least room that has
// enough, so that the others empty; and last takes a segment.
//
// A free finds its segment by masking the address, and there the page and the owner. The
// owner's own goes on the page's list. Another heap's block joins the chain this heap keeps
// for one page, which goes to that page with one compare-and-swap when the next remote free is
// for another page, at `chain_blocks` or a page's worth of bytes, on the slow path and at
// collect().
//
// A page with no block out goes back to its segment, unless it is its class's only one, which
// stays until two sweeps in a row have found it empty. A segment with no page out goes back to
// the store at once.
//
// Free pages in segments that others still use stay with the heap up to a bound: as much as its
// pages in use, or store_options::heap_free_bytes when that is more. Past it, a page that empties
// sends the free pages of at most one segment back to the system, one that has the average or more,
// so what just emptied can stand over the bound a while. Pages wanted again within purge_delay_ms
// raise the bound by as many, so that a program that swings fast soon keeps its peak; each
// purge_delay_ms halves the raise (without a clock only give_back ends it). Only a call acts on
// that: a page that empties, or collect(), which answers `later` while the raise holds memory.
//
// Failure: nullptr, at once, with the heap as it was (store_stats::refusals counts them).
// Misuse panics with the hardened policy, and is undefined with no_hardening: freeing a block
// twice, a pointer this heap's store never gave out, or with a size of another class; writing
// to a freed block (found when it is handed out again).
//
// One thread or core at a time uses a heap; no interrupt handler does. What any thread may do
// is free, through its own heap, a block that another heap of the same store allocated.
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/gheap/segment.hpp>
#include <vtr/gheap/store.hpp>

namespace vtr::gheap {

// What one heap holds: a walk of its segments, nothing counted on the way of a request.
struct heap_stats {
  std::size_t segments = 0;
  std::size_t pages = 0;       // pages of them in runs
  std::size_t blocks = 0;      // blocks out, those other heaps freed since included
  std::size_t block_bytes = 0; // their bytes, in whole blocks
};

// `store` must outlive the heap. Neither copied nor moved: segments hold its address.
template <class Store>
class heap {
public:
  using policy = typename Store::policy;
  using sync = typename policy::sync;
  using hardening = typename policy::hardening;
  using classes = typename Store::classes;
  static constexpr std::size_t chain_blocks = 32; // the most remote frees held back
  static constexpr std::size_t full_scan = 8;     // full pages looked at before a new one

  explicit heap(Store& store) noexcept : store_(&store), keys_(store.key_source()) {}
  heap(const heap&) = delete;
  heap& operator=(const heap&) = delete;
  // Every block is back (stop the other heaps and collect() them first); panics otherwise.
  ~heap();

  // At least `bytes`, aligned to `align` as the allocator concept says (0 bytes: a smallest
  // block), or nullptr.
  [[nodiscard]] void* allocate(std::size_t bytes, std::size_t align = alloc::natural) noexcept {
    if (!alloc::valid_alignment(align)) [[unlikely]]
      return nullptr;
    if (classes::is_small(bytes, align)) [[likely]]
      return allocate_class(classes::small_class(bytes, align));
    return allocate_other(bytes, align);
  }
  // The class, or that there is none, chosen at compile time.
  template <std::size_t Size, std::size_t Align = alloc::natural>
  [[nodiscard]] void* allocate() noexcept {
    static_assert(alloc::valid_alignment(Align));
    if constexpr (classes::serves(Size, Align))
      return allocate_class(
          std::integral_constant<std::size_t, classes::class_of(Size, Align)>::value);
    else
      return store_->allocate_large(Size, Align);
  }

  // Takes a block back; nullptr is ignored.
  void deallocate(void* block) noexcept {
    if (block == nullptr)
      return;
    if (segment_type::of(block) == block) [[unlikely]]
      return store_->deallocate_large(block);
    free_small(block, any_class{});
  }
  // The same, with the size and alignment it was allocated (or last reallocated) with.
  void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    if (block == nullptr)
      return;
    if constexpr (hardening::checks)
      if (classes::is_small(bytes, align)) [[likely]]
        return free_small(block, classes::small_class(bytes, align));
    if (!classes::serves(bytes, align)) [[unlikely]]
      return store_->deallocate_large(block);
    if constexpr (hardening::checks)
      free_small(block, classes::class_of(bytes, align));
    else
      free_small(block, any_class{});
  }
  template <std::size_t Size, std::size_t Align = alloc::natural>
  void deallocate(void* block) noexcept {
    deallocate(block, Size, Align);
  }

  // The bytes of `block` the caller may use: at least what it asked for. Any thread, while
  // another writes to the block: so it does not look into it, and answers for a free one.
  [[nodiscard]] std::size_t usable_size(const void* block) const noexcept {
    return usable_size(*store_, block);
  }

  // For a thread that has no heap: a free of `store`'s block (not null), and its size.
  static void deallocate_unowned(Store& store, void* block) noexcept
    requires sync::is_concurrent;
  static void deallocate_unowned(Store& store, void* block, std::size_t bytes,
                                 std::size_t align) noexcept
    requires sync::is_concurrent;
  [[nodiscard]] static std::size_t usable_size(const Store& store, const void* block) noexcept;

  // A block of `bytes` with the first of `block`'s bytes in it, as many as fit: `block` itself
  // when its size still suits, else a new one, `block` freed. nullptr when there is no memory:
  // `block` is then as it was. A null `block` is an allocation. Never frees for 0 bytes. The
  // hardened policy panics on a `block` it would not free.
  [[nodiscard]] void* reallocate(void* block, std::size_t bytes,
                                 std::size_t align = alloc::natural) noexcept;

  // For the owner's idle point: hands over the pending remote frees, looks through the next
  // `segments` of the heap's segments for blocks freed by others and pages to give back, and
  // has the store give back as many cached runs. Bounded by its argument; each call goes on
  // where the last stopped. An idle owner calls until the answer is not `now`: every segment
  // has then been looked at since the last find, and the next call starts a new round. An
  // owner that sleeps on `later` wakes for it; on `none`, nothing is left but what others free
  // from then on. With 0 `segments` it looks at none, so it can say `now` for ever.
  more collect(std::size_t segments = 2) noexcept;
  // For system_heap only, whose rounds go through several heaps. look: collect() without the
  // start of a new round, which end_round() makes: a heap looked through answers so until it
  // finds something or that is called.
  more look(std::size_t segments) noexcept;
  void end_round() noexcept {
    quiet_ = 0;
    kept_ = 0;
  }
  // The same for every segment, and the pages kept for the next allocation too.
  void collect_all() noexcept;
  // All the memory that can go back goes, now, for a program that will not need it soon: what
  // collect_all() finds, the store's cache whatever its delay, and the free pages inside
  // segments still in use, which breaks their huge pages. As long as the heap is large.
  void give_back() noexcept;
  // Only hands over the pending remote frees, for an owner about to stop for long.
  void flush() noexcept;

  [[nodiscard]] heap_stats stats() const noexcept;
  // The first thing found wrong with the heap's lists and counts, or nullptr. Walks all of
  // them; for tests, with no other heap freeing.
  [[nodiscard]] const char* inconsistency() const noexcept;

private:
  using segment_type = segment<sync, hardening, policy::shape>;
  using slot = page_slot<sync, hardening>;
  static constexpr bool concurrent = sync::is_concurrent;

  // A doubly linked list of page runs, in the order they were appended.
  struct run_list {
    slot* first = nullptr;
    slot* last = nullptr;
    void append(slot& run) noexcept;
    void remove(slot& run) noexcept;
  };
  struct no_list {};
  // A class's runs: those with a block to give, the first the one served from, and those found
  // full, the longest unlooked-at first (with one heap nobody would look: not kept).
  struct bin {
    run_list available;
    [[no_unique_address]] std::conditional_t<concurrent, run_list, no_list> full;
  };
  // Blocks of one page of another heap, freed here and not handed over.
  struct pending_chain {
    slot* page = nullptr;
    free_link* first = nullptr;
    free_link* last = nullptr;
    std::size_t blocks = 0;
  };
  struct no_chain {};

  VTR_ALLOC_FORCE_INLINE void* allocate_class(std::size_t cls) noexcept {
    if (slot* const run = bins_[cls].available.first) [[likely]]
      if (void* const block = run->page.pop()) [[likely]]
        return block;
    return allocate_slow(cls);
  }
  [[gnu::noinline]] void* allocate_slow(std::size_t cls) noexcept;
  // What small_class does not have.
  [[gnu::noinline]] void* allocate_other(std::size_t bytes, std::size_t align) noexcept {
    if (classes::serves(bytes, align)) [[likely]]
      return allocate_class(classes::class_of(bytes, align));
    return store_->allocate_large(bytes, align);
  }

  // The run an address is in, by the address alone, which any thread may ask of any block. The
  // hardened policy panics when there is none, or when no block of its class starts there. The
  // offset may still be behind the run's last block: page.holds() says.
  struct block_place {
    slot& run;
    std::size_t offset; // of the block from the run's first; 0 with no_hardening
  };
  // `Known`: the caller has found the block's segment in the map.
  template <bool Known = false>
  static block_place place_of(const Store& store, const void* block) noexcept;
  // The run of a small block that its caller gives up: every way to free or reallocate one
  // starts here. `self` is the caller's heap, or no heap's id; `cls` the block's class if the
  // caller says one. The hardened policy panics as place_of does, when the class is another,
  // when the block is free, and when the run has no such block: of `self`'s, one never handed
  // out; of another heap's, whose count may move meanwhile, one behind the last.
  struct any_class {}; // in `cls`'s place: the caller says none
  template <bool Known = false, class Class = any_class>
  static slot& run_given(const Store& store, const void* block, heap_id<sync> self,
                         Class cls = {}) noexcept;
  // A free of a small block. Where the map's first look does not find the segment the rest is
  // free_searched's, so that the common way calls nothing and saves no registers.
  template <class Class>
  void free_small(void* block, Class cls) noexcept;
  template <class Class>
  [[gnu::noinline]] void free_searched(void* block, Class cls) noexcept;
  void free_into(slot& run, void* block) noexcept;
  [[gnu::noinline]] void free_remote(slot& run, void* block) noexcept;
  // After a free by the owner to a run that was full or is empty now.
  [[gnu::noinline]] void after_free(slot& run) noexcept;

  slot* take_run(std::size_t cls) noexcept;
  segment_type* with_room(std::size_t pages) const noexcept;
  segment_type* add_segment() noexcept;
  void remove_segment(segment_type& one) noexcept;
  // Those of `pages`, a mask, that the system had taken back are in use again, or go as one.
  void reuse(segment_type& one, std::uint32_t pages) noexcept;
  void file(segment_type& one) noexcept;   // into the list of its longest free run
  void unfile(segment_type& one) noexcept; // out of it
  // A run with no block out: its pages back to its segment. True when that went back too.
  bool retire(slot& run) noexcept;
  void make_available(slot& run) noexcept;
  // One segment's runs, for collect: true when something was taken or given back. The free
  // pages left go back too when `return_pages` says so, or the store's target.
  bool sweep(bool keep_none, bool return_pages = false) noexcept;
  bool sweep_run(slot& run, bool keep_none, bool& segment_gone) noexcept;
  void return_free_pages(segment_type& one) noexcept;

  // The bound on free pages (the header comment), where the store returns pages at all: these
  // members and what follows exist only then.
  static constexpr bool returns = Store::returns_pages;
  struct free_bound {
    std::uint32_t used = 0;     // pages in runs
    std::uint32_t returned = 0; // the segments' `returned`, a count
    std::uint32_t missed = 0;   // pages returned too soon: what trim() adds to the bound
    bool refused = false;       // the provider keeps what it is offered, so trim() stops
    // The start of the delay that counts for missed: when trim() last returned some with missed
    // at 0, or last halved it. Not each return, or steady ones would put the halving off for
    // ever.
    [[no_unique_address]] typename Store::moment since{};
    segment_type* next = nullptr; // the one trim() looks at next; null as ring_ is
  };
  struct no_bound {};
  // Pages that are free in a segment in use, and that the system has not taken back.
  [[nodiscard]] std::size_t free_kept() const noexcept {
    return segments_ * (segment_type::pages - 1) - bound_.used - bound_.returned;
  }
  // The bound without what `missed` adds, in pages.
  [[nodiscard]] std::size_t plain_bound() const noexcept {
    const std::size_t least = store_->heap_free_bytes() / policy::shape.page_bytes;
    return bound_.used > least ? bound_.used : least;
  }
  // Whether time alone will bring the bound below what is kept.
  [[nodiscard]] bool bound_falls() const noexcept {
    if constexpr (returns && Store::has_clock)
      return bound_.missed != 0 && free_kept() > plain_bound();
    else
      return false;
  }
  // After a page emptied, and for collect: the header comment's bound. The pages of one segment
  // at most, of `trim_looks` looked at. Whether some went.
  bool trim() noexcept;
  static constexpr std::size_t trim_looks = 8;

  Store* store_;
  bin bins_[classes::count]{};
  segment_type* filed_[segment_type::pages] = {}; // segments by their longest free run
  std::uint32_t rooms_ = 0;                       // which of filed_ are not empty, a bit each
  // Of look()'s round, in one word: the sweeps since one found something, and whether any of
  // those left an empty page for the next allocation.
  std::uint32_t quiet_ : 31 = 0;
  std::uint32_t kept_ : 1 = 0;
  std::size_t segments_ = 0;
  segment_type* ring_ = nullptr; // all of them; the one the next sweep looks at
  [[no_unique_address]] std::conditional_t<returns, free_bound, no_bound> bound_{};
  [[no_unique_address]] typename hardening::key_source keys_;
  [[no_unique_address]] std::conditional_t<concurrent, pending_chain, no_chain> chain_;
};

} // namespace vtr::gheap

#include <vtr/gheap/detail/heap_impl.hpp>
