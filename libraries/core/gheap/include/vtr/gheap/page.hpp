// One page of the general heap (decision 0205 items 3, 4, 7 and 8): the descriptor of a run
// of equal blocks, allocated from by the heap that owns it and freed to from any core. The
// descriptor is kept apart from the blocks, which hold only the links of the free ones; it
// owns no memory, and the caller passes the blocks' address.
//
// What a build does not select costs it nothing, which the gate gheap_page_footprint holds:
//   Sync       alloc::local, for one core: no remote list, no heap ids, no atomic
//              instruction. alloc::concurrent: other heaps free to the page too.
//   Hardening  what a free block holds and what is checked (hardening.hpp).
//
// A block is on one of three lists, or never used yet:
//   free_         what allocate takes from. The owner's alone.
//   local_free_   what the owner freed. Becomes free_ when that is empty, so an allocation
//                 tests one list, and the slow path runs once a round of the page.
//   remote_       what other heaps freed: pushed with a compare-and-swap (release), taken
//                 whole by the owner with one exchange (acquire), so there is no ABA.
// After a push the freeing core touches neither the page nor its blocks: from then on the
// owner may give the memory back.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/hardening.hpp>

namespace vtr::gheap {

// The policy of this build: concurrent when hosted, or for more than one CPU.
using build_sync = std::conditional_t<(__STDC_HOSTED__ || VTR_ALLOC_MAX_CPUS > 1),
                                      alloc::concurrent, alloc::local>;

// Which heap: the one that owns a page, or the one freeing a block. No two live heaps have
// the same value; a heap uses its own address.
template <class Sync>
struct heap_id {
  std::uintptr_t value = 0;
  static heap_id of(const void* heap) noexcept { return {reinterpret_cast<std::uintptr_t>(heap)}; }
  friend constexpr bool operator==(heap_id, heap_id) noexcept = default;
};
// On one core there is one heap: every id is equal, so a comparison is no code.
template <>
struct heap_id<alloc::local> {
  static constexpr heap_id of(const void*) noexcept { return {}; }
  friend constexpr bool operator==(heap_id, heap_id) noexcept { return true; }
};

// The blocks other heaps freed to a page.
template <class Sync>
class remote_list {
public:
  // Any thread. The chain `first` to `last`, linked already but for `last`, whose link is
  // written here.
  template <class Hardening>
  void push(typename Hardening::page_key key, free_link* first, free_link* last) noexcept {
    free_link* head = head_.load(std::memory_order_relaxed);
    do {
      Hardening::link(key, last, head);
    } while (!head_.compare_exchange_weak(head, first, std::memory_order_release,
                                          std::memory_order_relaxed));
  }
  // The owner only: the whole list, or nullptr with no atomic read-modify-write.
  free_link* take() noexcept {
    if (head_.load(std::memory_order_relaxed) == nullptr)
      return nullptr;
    return head_.exchange(nullptr, std::memory_order_acquire);
  }

private:
  typename Sync::template atomic<free_link*> head_{nullptr}; // the block pushed last
};
// On one core nothing is remote.
template <>
class remote_list<alloc::local> {
public:
  template <class Hardening>
  static void push(typename Hardening::page_key, free_link*, free_link*) noexcept {}
  static constexpr free_link* take() noexcept { return nullptr; }
};

// The descriptor. deallocate_remote, link_remote, push_remote, block_bytes, looks_free and holds
// are any heap's that has a block of the page; the rest and the constructor are the owner's.
// Neither copied nor moved: other cores hold its address.
template <class Sync = build_sync, class Hardening = hardened>
class block_page {
public:
  using page_key = typename Hardening::page_key;
  static constexpr std::size_t cache_line = 64;

  // A page of `capacity` blocks of `block_bytes`, a multiple of a link's alignment that holds
  // what the policy writes in a free block. Touches no block.
  constexpr block_page(std::uint32_t block_bytes, std::uint32_t capacity, page_key key) noexcept
      : bytes_(capacity * block_bytes), block_bytes_(block_bytes), key_(key) {
    VTR_ASSERT(block_bytes >= Hardening::link_bytes && block_bytes % alignof(free_link) == 0);
  }
  block_page(const block_page&) = delete;
  block_page& operator=(const block_page&) = delete;

  // A block, or nullptr when all are out. `blocks` is the first block's address, the same at
  // every call. Panics when a hardened page finds the block written to since its free.
  [[nodiscard]] void* allocate(std::byte* blocks) noexcept {
    if (free_ == nullptr && !refill(blocks))
      return nullptr;
    return take_top();
  }
  // The same from the list of blocks at hand only: nullptr says to call allocate.
  [[nodiscard]] void* pop() noexcept { return free_ == nullptr ? nullptr : take_top(); }

  // The owner takes back a block of this page.
  void deallocate(void* block) noexcept {
    free_link* const link = ::new (block) free_link;
    Hardening::link(key_, link, local_free_);
    local_free_ = link;
    --used_;
  }
  // Any other heap, or a thread that has none, does.
  void deallocate_remote(void* block) noexcept {
    free_link* const link = ::new (block) free_link;
    push_remote(link, link);
  }
  // The same in chains: link_remote puts a block before `next` (nullptr: the chain's last) and
  // returns the chain's new first; push_remote hands a chain over.
  free_link* link_remote(void* block, free_link* next) noexcept {
    free_link* const link = ::new (block) free_link;
    Hardening::link(key_, link, next);
    return link;
  }
  void push_remote(free_link* first, free_link* last) noexcept {
    remote_.template push<Hardening>(key_, first, last);
  }

  // Takes back now what other heaps freed. Whether there was any.
  bool take_remote() noexcept {
    free_link* const remote = remote_.take();
    if (remote == nullptr)
      return false;
    free_link* const last = count_remote(remote);
    Hardening::link(key_, last, local_free_);
    local_free_ = remote;
    return true;
  }

  // Blocks out, those freed by other heaps and not yet taken back included.
  [[nodiscard]] std::uint32_t used() const noexcept { return used_; }
  [[nodiscard]] std::uint32_t capacity() const noexcept { return bytes_ / block_bytes_; }
  [[nodiscard]] std::uint32_t block_bytes() const noexcept { return block_bytes_; }

  // Whether a hardened page finds in `block`, which is being freed, what only a free block
  // holds, and `next` the block it leads to. Always true with no_hardening.
  [[nodiscard]] bool looks_free(const void* block, const void*& next) const noexcept {
    if (!Hardening::marked(key_, block))
      return false;
    std::uintptr_t bits;
    __builtin_memcpy(&bits, block, sizeof bits);
    next = Hardening::decode(key_, bits);
    return true;
  }

  // Whether the block `offset` bytes into the page is one of its blocks, and not what is left
  // over behind them. Any thread.
  [[nodiscard]] bool holds(std::size_t offset) const noexcept { return offset < bytes_; }
  // Whether it was ever handed out. The owner only.
  [[nodiscard]] bool ever_used(std::size_t offset) const noexcept { return offset < carved_bytes_; }

  // Whether the owner's lists are what they should be: each link in one of the blocks, their
  // number what is neither out nor never used. Walks them; for tests.
  [[nodiscard]] bool consistent(const std::byte* blocks) const noexcept {
    const std::uint32_t carved = carved_bytes_ / block_bytes_;
    std::uint32_t found = 0;
    for (const free_link* list : {free_, local_free_})
      for (const free_link* at = list; at != nullptr; at = Hardening::decode(key_, at->bits)) {
        const auto offset =
            reinterpret_cast<std::uintptr_t>(at) - reinterpret_cast<std::uintptr_t>(blocks);
        if (offset >= carved_bytes_ || offset % block_bytes_ != 0 || !Hardening::marked(key_, at) ||
            ++found > carved)
          return false;
      }
    return carved_bytes_ <= bytes_ && found + used_ == carved;
  }

private:
  void* take_top() noexcept {
    free_link* const top = free_;
    if (!Hardening::marked(key_, top)) [[unlikely]]
      vtr::panic("gheap: a freed block was written to");
    free_ = Hardening::decode(key_, top->bits);
    Hardening::unmark(top);
    ++used_;
    return top;
  }

  // Counts a list taken from remote_ out of used_, and returns its last block.
  free_link* count_remote(free_link* list) noexcept {
    for (free_link* at = list;;) {
      if constexpr (Hardening::checks) {
        // A block freed twice makes the list a loop, or longer than what is out.
        if (used_ == 0) [[unlikely]]
          vtr::panic("gheap: double free");
        if (!Hardening::marked(key_, at)) [[unlikely]]
          vtr::panic("gheap: a freed block was written to");
      }
      --used_;
      free_link* const next = Hardening::decode(key_, at->bits);
      if (next == nullptr)
        return at;
      at = next;
    }
  }

  // Makes free_ non-empty: the owner's frees, else other heaps', else a block never used.
  // False when there is none.
  bool refill(std::byte* blocks) noexcept {
    free_ = std::exchange(local_free_, nullptr);
    if (free_ == nullptr) {
      // Into free_ only when there is one: on one core even a store of null would remain.
      if (free_link* const remote = remote_.take()) {
        count_remote(remote);
        free_ = remote;
        return true;
      }
    }
    if (free_ == nullptr && carved_bytes_ < bytes_) {
      std::byte* const fresh = blocks + carved_bytes_;
      free_ = ::new (static_cast<void*>(fresh)) free_link;
      Hardening::link(key_, free_, nullptr);
      carved_bytes_ += block_bytes_;
    }
    return free_ != nullptr;
  }

  // The owner's alone, written at every call.
  free_link* free_ = nullptr;
  free_link* local_free_ = nullptr;
  std::uint32_t used_ = 0;         // blocks out
  std::uint32_t carved_bytes_ = 0; // of the blocks ever handed out, the first ones
  // What a free by another core reads, and its list: with more cores than one on a cache line
  // of their own, which the owner's calls do not take away.
  static constexpr std::size_t others_align =
      Sync::is_concurrent ? cache_line : alignof(std::uint32_t);
  alignas(others_align) std::uint32_t bytes_; // of all its blocks
  std::uint32_t block_bytes_;
  [[no_unique_address]] page_key key_;
  [[no_unique_address]] remote_list<Sync> remote_;
};

} // namespace vtr::gheap
