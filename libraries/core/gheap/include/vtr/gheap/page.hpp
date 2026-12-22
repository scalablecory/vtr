// One page of the general heap (decision 0205 items 3, 4, 7 and 8): the descriptor of a run
// of equal blocks, allocated from by the heap that owns it and freed to from any core. The
// descriptor is kept apart from the blocks, which hold only the links of the free ones; it
// owns no memory, and the caller passes the blocks' address.
//
// What a build does not select costs it nothing, which the gate gheap_page_footprint holds:
//   Sync       alloc::local, for one core: no remote list, no heap ids, no atomic
//              instruction. alloc::concurrent: other heaps free to the page too.
//   Hardening  no_hardening: links are plain pointers. hardened: each link is encoded with
//              the page's key, so an overwritten one leads nowhere an attacker chose.
//
// A block is on one of three lists, or never used yet:
//   free_         what allocate takes from. The owner's alone.
//   local_free_   what the owner freed. Becomes free_ when that is empty, so an allocation
//                 tests one list, and the slow path runs once a round of the page.
//   remote_       what other heaps freed: pushed with a compare-and-swap (release), taken
//                 whole by the owner with one exchange (acquire), so there is no ABA.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::gheap {

// The policy of this build: concurrent when hosted, or for more than one CPU.
using build_sync = std::conditional_t<(__STDC_HOSTED__ || VTR_ALLOC_MAX_CPUS > 1),
                                      alloc::concurrent, alloc::local>;

// What a free block holds: the next free block of its list, as the page's hardening policy
// encodes it.
struct free_link {
  std::uintptr_t bits;
};

// Hardening policy: links are the pointers themselves.
struct no_hardening {
  struct page_key {};
  static std::uintptr_t encode(page_key, free_link* next) noexcept {
    return reinterpret_cast<std::uintptr_t>(next);
  }
  static free_link* decode(page_key, std::uintptr_t bits) noexcept {
    return reinterpret_cast<free_link*>(bits);
  }
};

// Hardening policy, the default: links are encoded with a key of the page's own. It only
// encodes; it does not detect a double free or a foreign pointer.
struct hardened {
  // The key, from the host's entropy. No default: a page without one does not compile.
  struct page_key {
    explicit constexpr page_key(std::uintptr_t entropy) noexcept : bits(entropy) {}
    std::uintptr_t bits;
  };
  static std::uintptr_t encode(page_key key, free_link* next) noexcept {
    return reinterpret_cast<std::uintptr_t>(next) ^ key.bits;
  }
  static free_link* decode(page_key key, std::uintptr_t bits) noexcept {
    return reinterpret_cast<free_link*>(bits ^ key.bits);
  }
};

// Which heap: the one that owns a page, or the one freeing a block.
template <class Sync>
struct heap_id {
  std::uint32_t value = 0;
  friend constexpr bool operator==(heap_id, heap_id) noexcept = default;
};
// On one core there is one heap: every id is equal, so a comparison is no code.
template <>
struct heap_id<alloc::local> {
  friend constexpr bool operator==(heap_id, heap_id) noexcept { return true; }
};

// The blocks other heaps freed to a page.
template <class Sync>
class remote_list {
public:
  // Any thread. `link` is the freed block's, and is written here.
  template <class Hardening>
  void push(typename Hardening::page_key key, free_link* link) noexcept {
    free_link* head = head_.load(std::memory_order_relaxed);
    do {
      link->bits = Hardening::encode(key, head);
    } while (!head_.compare_exchange_weak(head, link, std::memory_order_release,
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
  static void push(typename Hardening::page_key, free_link*) noexcept {}
  static constexpr free_link* take() noexcept { return nullptr; }
};

// The descriptor. allocate, used and the constructor are the owning heap's; deallocate is any
// heap's. Neither copied nor moved: other cores hold its address.
template <class Sync = build_sync, class Hardening = hardened>
class block_page {
public:
  using id = heap_id<Sync>;
  using page_key = typename Hardening::page_key;

  // A page of `capacity` blocks of `block_bytes`, a multiple of a link's alignment that holds
  // one. Touches no block.
  constexpr block_page(std::uint32_t block_bytes, std::uint32_t capacity, page_key key) noexcept
      : capacity_(capacity), block_bytes_(block_bytes), key_(key) {
    VTR_ASSERT(block_bytes >= sizeof(free_link) && block_bytes % alignof(free_link) == 0);
  }
  block_page(const block_page&) = delete;
  block_page& operator=(const block_page&) = delete;

  // A block, or nullptr when all are out. `blocks` is the first block's address, the same at
  // every call.
  [[nodiscard]] void* allocate(std::byte* blocks) noexcept {
    if (free_ == nullptr && !refill(blocks))
      return nullptr;
    free_link* const top = free_;
    free_ = Hardening::decode(key_, top->bits);
    ++used_;
    return top;
  }

  // Takes back a block of this page. `owner` is the page's heap, `self` the caller's.
  void deallocate(void* block, id owner, id self) noexcept {
    if (owner != self) {
      remote_.template push<Hardening>(key_, ::new (block) free_link);
      return;
    }
    local_free_ = ::new (block) free_link{Hardening::encode(key_, local_free_)};
    --used_;
  }

  // Blocks out, those freed by other heaps and not yet taken back included.
  [[nodiscard]] std::uint32_t used() const noexcept { return used_; }

private:
  // Makes free_ non-empty: the owner's frees, else other heaps', else a block never used.
  // False when there is none.
  bool refill(std::byte* blocks) noexcept {
    free_ = std::exchange(local_free_, nullptr);
    if (free_ == nullptr) {
      // Into free_ only when there is one: on one core even a store of null would remain.
      if (free_link* const remote = remote_.take()) {
        for (const free_link* at = remote; at != nullptr; at = Hardening::decode(key_, at->bits))
          --used_;
        free_ = remote;
        return true;
      }
    }
    if (free_ == nullptr && carved_ < capacity_) {
      std::byte* const fresh = blocks + std::size_t{carved_} * block_bytes_;
      free_ = ::new (static_cast<void*>(fresh)) free_link{Hardening::encode(key_, nullptr)};
      ++carved_;
    }
    return free_ != nullptr;
  }

  free_link* free_ = nullptr;
  free_link* local_free_ = nullptr;
  std::uint32_t used_ = 0;   // blocks out
  std::uint32_t carved_ = 0; // blocks ever handed out, the first ones
  std::uint32_t capacity_;
  std::uint32_t block_bytes_;
  [[no_unique_address]] page_key key_;
  [[no_unique_address]] remote_list<Sync> remote_;
};

} // namespace vtr::gheap
