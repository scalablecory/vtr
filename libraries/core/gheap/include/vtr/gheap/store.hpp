// What the heaps of one program share (decision 0205 items 7, 10, 13 and 14): the provider
// their memory comes from, the blocks too large for a segment, the map of what is out, and a
// small cache of memory on its way back.
//
// A large block is a run of its own from the provider, aligned to a segment and a whole number
// of huge pages when it is at least one. It has no header: it is the only kind of block that
// starts a segment, which is how a free tells it from the others, and the map holds its size.
// It belongs to no heap, so any thread allocates and frees one here.
//
// Memory given back waits in the cache for `purge_delay_ms`, to serve the next request, then
// goes to the provider: a few runs a call, from the heaps' slow path and collect(). There is
// no thread for it. The cache is bounded in runs and bytes; past either the oldest goes back
// at once.
//
// With alloc::concurrent every member is any thread's. A spin lock is held for the few steps a
// call takes here, and another across the provider's calls, as a provider has none of its own:
// what the cache serves or keeps does not wait for the system to take back another thread's
// memory. With alloc::local there is neither. Never from an interrupt handler.
//
// When neither the cache nor the provider has memory the program ends: "out of memory: general
// heap" and the bytes asked for (decision 0295).
#pragma once

#include <atomic>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vtr/allocators/paging.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/gheap/classes.hpp>
#include <vtr/gheap/page.hpp>
#include <vtr/gheap/segment_map.hpp>
#include <vtr/gheap/spin_lock.hpp>

namespace vtr::gheap {

// The time a purge delay is measured in, in milliseconds from any start; never goes back.
template <class C>
concept purge_clock = requires {
  { C::now_ms() } noexcept -> std::same_as<std::uint64_t>;
};
// No clock: nothing is delayed, so memory goes back at the first call that may give it back.
struct no_clock {};

// A heap's compile-time choices.
template <class Sync = build_sync, class Hardening = hardened, heap_shape Shape = build_shape,
          class Clock = no_clock>
struct heap_policy {
  using sync = Sync;
  using hardening = Hardening;
  using clock = Clock;
  static constexpr heap_shape shape = Shape;
};

// A store's run-time choices.
struct store_options {
  // How long memory waits for its next use before it goes back. Needs a clock.
  std::uint32_t purge_delay_ms = 1000;
  // The most the cache holds.
  std::size_t cache_bytes = std::size_t{64} << 20;
  // Above this many bytes from the provider the cache keeps nothing, and heaps return the free
  // pages inside segments still in use, which breaks their huge pages.
  std::size_t memory_target = SIZE_MAX;
  // The most free memory each heap keeps inside segments still in use, or as much as it has in
  // use when that is more (heap.hpp). For each thread's heap, so less than the cache's. Without
  // effect over a provider that never takes pages (alloc::may_take_pages).
  std::size_t heap_free_bytes = std::size_t{8} << 20;
};

// What is left to do after a step of giving memory back; the greater asks for the sooner call.
enum class more : std::uint8_t {
  none,  // nothing, until somebody allocates or frees
  later, // something waits for its next use: call again when purge_delay_ms has passed
  now    // the step's bound ended it: call again when there is time. Not for ever: each call
         // gives something back, takes something back or looks at what is not looked at yet
};

// What a store holds, in bytes unless it says otherwise.
struct store_stats {
  // From the provider for segments, large blocks and the cache, and not given back.
  std::size_t held = 0;
  std::size_t overhead = 0;      // from the provider for the store itself: its map, heaps
  std::size_t returned = 0;      // of those, taken back by the system meanwhile (decommit)
  std::size_t cached = 0;        // of held, waiting in the cache
  std::size_t segments = 0;      // segments out, a count
  std::size_t large_blocks = 0;  // large blocks out, a count
  std::size_t large_bytes = 0;   // their bytes
  std::size_t huge_refusals = 0; // huge requests the provider backed with smaller pages, a count
};

// `provider` must outlive the store, the store its heaps. Neither copied nor moved.
template <alloc::paging_provider Provider, class Policy = heap_policy<>>
class segment_store {
public:
  using policy = Policy;
  using sync = typename Policy::sync;
  using classes = size_classes<Policy::shape>;
  using seed = typename Policy::hardening::seed;
  static constexpr std::size_t segment_bytes = Policy::shape.segment_bytes;
  // Whether free pages of a segment in use can go back to the provider at all.
  static constexpr bool returns_pages = alloc::may_take_pages<Provider>;

  // `keys`: what every page's key is drawn from, so from the host's entropy source. Takes no
  // memory yet.
  segment_store(Provider& provider, seed keys, store_options options = {}) noexcept
      : provider_(&provider),
        options_{options.purge_delay_ms, options.cache_bytes, options.memory_target},
        heap_free_(options.heap_free_bytes), keys_(keys) {
    VTR_ASSERT(provider.page_size() > 63 && segment_bytes % provider.page_size() == 0);
  }
  segment_store(const segment_store&) = delete;
  segment_store& operator=(const segment_store&) = delete;
  // Gives everything back. Panics when a segment or a large block is still out.
  ~segment_store();

  // A block of at least `bytes`, aligned to `align` (valid) and to a segment.
  [[nodiscard, gnu::noinline]] void* allocate_large(std::size_t bytes, std::size_t align) noexcept;
  // Panics when `block`, which starts a segment, is no large block that is out. Out of line, so
  // that a heap's free of a small block does not grow by it.
  [[gnu::noinline]] void deallocate_large(void* block) noexcept;
  // Its bytes; panics as deallocate_large does.
  [[nodiscard]] std::size_t large_bytes(const void* block) const noexcept {
    return bytes_in(large_word(block));
  }

  // Memory of one segment.
  [[nodiscard]] std::byte* take_segment() noexcept;
  void give_segment(std::byte* memory) noexcept;
  // Whether `base` is a segment that is out. With no_hardening nothing records it: true.
  [[nodiscard]] bool owns_segment(const void* base) const noexcept {
    if constexpr (!Policy::hardening::checks)
      return true;
    else
      return map_.find(reinterpret_cast<std::uintptr_t>(base)) == segment_word;
  }
  // The same by the map's first look and no call: false says to ask owns_segment.
  [[nodiscard]] bool owns_segment_at_once(const void* base) const noexcept {
    if constexpr (!Policy::hardening::checks)
      return true;
    else
      return map_.find_at_once(reinterpret_cast<std::uintptr_t>(base)) == segment_word;
  }

  // Whether `address` lies in a segment that is out, or in the first segment_bytes of a large
  // block that is. A large block may end before those do, and what follows it is not ours.
  [[nodiscard]] bool owns(const void* address) const noexcept
    requires(Policy::hardening::checks)
  {
    const auto at = reinterpret_cast<std::uintptr_t>(address);
    const std::uintptr_t offset = at % segment_bytes;
    const std::uintptr_t word = map_.find(at - offset);
    return word == segment_word || (word != map_.absent && offset < bytes_in(word));
  }

  // Memory for something as long-lived as the program, such as a heap: whole pages that never
  // go back, not even with the store.
  [[nodiscard]] std::byte* allocate_permanent(std::size_t bytes) noexcept;

  // Gives back up to `runs` cached runs whose delay has passed. `now` when there are more of
  // those, `later` when all that is cached still waits.
  more purge(std::size_t runs) noexcept;
  // Gives back every cached run, whatever its delay.
  void purge_all() noexcept;

  // Whether the memory held is above the target, a heap's cue to return_pages.
  [[nodiscard]] bool over_target() const noexcept {
    return options_.memory_target != SIZE_MAX &&
           held_.load(std::memory_order_relaxed) - returned_.load(std::memory_order_relaxed) >
               options_.memory_target;
  }
  [[nodiscard]] std::size_t heap_free_bytes() const noexcept
    requires(returns_pages)
  {
    return heap_free_.bytes;
  }
  // When something happened, by the policy's clock: nothing without one.
  struct no_moment {};
  using moment = std::conditional_t<purge_clock<typename Policy::clock>, std::uint64_t, no_moment>;
  [[nodiscard]] static moment now() noexcept {
    if constexpr (purge_clock<typename Policy::clock>)
      return Policy::clock::now_ms();
    else
      return {};
  }
  static constexpr bool has_clock = purge_clock<typename Policy::clock>;
  // How many times purge_delay_ms has passed since then: 0 without a clock.
  [[nodiscard]] std::uint64_t delays_since([[maybe_unused]] moment then) const noexcept {
    if constexpr (has_clock)
      return options_.purge_delay_ms == 0 ? UINT64_MAX : (now() - then) / options_.purge_delay_ms;
    else
      return 0;
  }
  // Offers the system free pages of a segment that is out; false when they stay. A provider
  // that has kept some, as one without an operating system does, is not asked again.
  bool return_pages(std::span<std::byte> pages) noexcept;
  // Pages offered and taken are in use again.
  void reuse_pages(std::size_t bytes) noexcept {
    returned_.fetch_sub(bytes, std::memory_order_relaxed);
  }

  [[nodiscard]] store_stats stats() const noexcept;

  // For a new heap: what it draws its pages' keys with, from keys().
  [[nodiscard]] typename Policy::hardening::key_source key_source() noexcept {
    const guard hold(lock_);
    return key_sources_.next();
  }
  [[nodiscard]] const seed& keys() const noexcept { return keys_; }

  // Holds what heaps share still, for system_heap::before_fork only.
  void lock() noexcept {
    lock_.lock();
    provider_lock_.lock();
  }
  void unlock() noexcept {
    provider_lock_.unlock();
    lock_.unlock();
  }

private:
  using lock_type = spin_lock<sync>;
  // Another type, so that on one core, where locks are empty, neither takes a byte.
  struct other_lock : lock_type {};
  template <class Lock>
  using guard = lock_guard<Lock>;

  // A run from the provider: what deallocate needs again.
  struct run {
    std::byte* base = nullptr;
    std::size_t bytes = 0;
    std::size_t align = 0;
  };
  struct cached_run {
    run memory;
    std::uint64_t since_ms = 0;
  };
  static constexpr std::size_t cache_runs = 16;

  // A map entry's word: a segment, or a large block's bytes (whole pages, so their low bits
  // are free) with its alignment's log2 in those bits.
  static constexpr std::uintptr_t segment_word = 0;
  static constexpr std::size_t bytes_in(std::uintptr_t word) noexcept {
    return word & ~std::size_t{63};
  }
  [[nodiscard]] std::uintptr_t large_word(const void* block) const noexcept;

  static std::uint64_t now_ms() noexcept {
    if constexpr (purge_clock<typename Policy::clock>)
      return Policy::clock::now_ms();
    else
      return 0;
  }
  [[nodiscard]] bool due(const cached_run& one, std::uint64_t now) const noexcept {
    return !purge_clock<typename Policy::clock> || now - one.since_ms >= options_.purge_delay_ms;
  }
  static constexpr std::size_t round_to(std::size_t bytes, std::size_t page) noexcept {
    return alloc::align_up(bytes == 0 ? 1 : bytes, page);
  }
  // The page size to ask for: the largest that leaves at most an eighth unused.
  [[nodiscard]] std::size_t page_for(std::size_t bytes) const noexcept;

  // Which cached runs will do: exactly the size and alignment asked for (a segment goes back
  // as one, and records neither), or one up to a quarter larger.
  enum class fit : std::uint8_t { exact, roomy };

  // The provider, each call under its lock: for the map, which grows while lock_ is held.
  struct locked_provider {
    segment_store& store;
    auto allocate(std::size_t bytes, std::size_t align) noexcept {
      const guard hold(store.provider_lock_);
      return store.provider_->allocate(bytes, align);
    }
    void deallocate(std::span<std::byte> memory, std::size_t align) noexcept {
      const guard hold(store.provider_lock_);
      store.provider_->deallocate(memory, align);
    }
    [[nodiscard]] std::size_t page_size() const noexcept { return store.provider_->page_size(); }
  };

  // Called with neither lock held, and out of line, as several members each call them. From the
  // cache or the provider, never empty; to the cache or the provider.
  [[gnu::noinline]] run take(std::size_t bytes, std::size_t align, fit how) noexcept;
  [[gnu::noinline]] void give(run memory) noexcept;
  run obtain(std::size_t bytes, std::size_t align) noexcept; // from the provider; empty: none
  [[gnu::noinline]] void release(run memory) noexcept;       // to the provider
  // The oldest cached run to the provider if it is due, or `any` is. Whether one went.
  bool drop_oldest(bool any) noexcept;
  // Called with lock_ held. A cached run out of the cache; a run into the map.
  run uncache(std::size_t index) noexcept;
  void record(run got, std::uintptr_t word) noexcept;

  // store_options, but for heap_free_bytes, which only a store that returns pages keeps.
  struct common_options {
    std::uint32_t purge_delay_ms;
    std::size_t cache_bytes;
    std::size_t memory_target;
  };
  struct free_option {
    std::size_t bytes;
    constexpr explicit free_option(std::size_t most) noexcept : bytes(most) {}
  };
  struct no_free_option {
    constexpr explicit no_free_option(std::size_t /*most*/) noexcept {}
  };

  Provider* provider_;
  common_options options_;
  [[no_unique_address]] std::conditional_t<returns_pages, free_option, no_free_option> heap_free_;
  [[no_unique_address]] seed keys_;
  [[no_unique_address]] typename Policy::hardening::key_sources key_sources_{};
  // The provider's calls are under provider_lock_, all the rest under lock_. The second is held
  // while the first is taken when the map grows, and never the other way round.
  [[no_unique_address]] mutable lock_type lock_{};
  [[no_unique_address]] other_lock provider_lock_{};
  segment_map<sync, segment_bytes> map_; // hardened: all that is out; else the large blocks
  cached_run cache_[cache_runs]{};       // the first cached_, oldest first
  std::size_t cached_ = 0;
  bool keeps_pages_ = false; // the provider refused a decommit; under provider_lock_
  // But for held and returned, which are read and written without lock_. Its overhead lacks the
  // map.
  store_stats stats_{};
  typename sync::template atomic<std::size_t> held_{0};
  typename sync::template atomic<std::size_t> returned_{0};
};

} // namespace vtr::gheap

#include <vtr/gheap/detail/store_impl.hpp>
