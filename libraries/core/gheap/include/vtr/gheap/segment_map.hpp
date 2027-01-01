// Which segments and large blocks a store has given out (decision 0205 item 14): a hash table
// from a base address to a word about it. Any thread looks an address up without a lock, to
// tell a block of the heap's from a foreign pointer before it reads the header there; the
// store changes the table under its lock.
//
// Open addressing. A removed entry's place is used again, and an entry goes into the first
// place free on its path, so a live entry's path stays as short as it was. A search for what
// is not there ends at a place never used, of which removals leave ever fewer, or as far from
// its first place as any entry ever was put: a program with another allocator beside the heap
// makes one for each of that one's blocks. At half full a table of twice the size replaces it.
// A reader may still be in the old one, so that one is kept until the map is released; all the
// old ones together are smaller than the current.
//
// Why a reader needs no more: whoever frees a block got it from an allocation after the
// segment's insertion, so it sees the table, the entry and the farthest place of then or later
// ones, and a segment with a block out is not removed.
#pragma once

#include <atomic>
#include <bit>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::gheap {

// `SegmentBytes` is what every base is aligned to.
template <class Sync, std::size_t SegmentBytes>
class segment_map {
  template <class T>
  using atomic = typename Sync::template atomic<T>;

public:
  segment_map() noexcept { use({first_, first_log2}); }
  segment_map(const segment_map&) = delete;
  segment_map& operator=(const segment_map&) = delete;

  // Any thread: the word inserted with `base`, or `absent`. Nearly every live entry is in the
  // place its hash gives; every free asks, so that one look is inline and no more is.
  static constexpr std::uintptr_t absent = UINTPTR_MAX;
  [[nodiscard]] VTR_ALLOC_FORCE_INLINE std::uintptr_t find(std::uintptr_t base) const noexcept {
    const table at = current();
    const entry& first = at.entries[hash(base, at.log2)];
    if (first.base.load(std::memory_order_acquire) == base) [[likely]]
      return first.word.load(std::memory_order_relaxed);
    return search(at, base);
  }
  // Only that first look: `absent` says to call find().
  [[nodiscard]] VTR_ALLOC_FORCE_INLINE std::uintptr_t
  find_at_once(std::uintptr_t base) const noexcept {
    const table at = current();
    const entry& first = at.entries[hash(base, at.log2)];
    return first.base.load(std::memory_order_acquire) == base
               ? first.word.load(std::memory_order_relaxed)
               : absent;
  }

  // Under the store's lock, as the rest are. `base` is not in the map; `word` is not
  // `absent`. A larger table comes from `provider`; without memory for it the program ends.
  template <alloc::memory_provider Provider>
  void insert(std::uintptr_t base, std::uintptr_t word, Provider& provider) noexcept {
    if (live_ + 1 > (std::size_t{1} << current().log2) / 2)
      grow(provider);
    place(current(), base, word);
    ++live_;
  }
  // `base` is in the map.
  void erase(std::uintptr_t base) noexcept {
    const table at = current();
    std::size_t place = hash(base, at.log2);
    while (at.entries[place].base.load(std::memory_order_relaxed) != base)
      place = (place + 1) & mask(at.log2);
    at.entries[place].base.store(removed, std::memory_order_relaxed);
    --live_;
  }
  [[nodiscard]] std::size_t size() const noexcept { return live_; }

  // The bytes of the tables that came from the provider.
  template <alloc::memory_provider Provider>
  [[nodiscard]] std::size_t table_bytes(const Provider& provider) const noexcept {
    std::size_t bytes = 0;
    for (std::size_t i = 0; i < levels && tables_[i] != nullptr; ++i)
      bytes += bytes_at(i, provider);
    return bytes;
  }

  // Gives every table's memory back. The map is empty, and nobody reads it any more.
  template <alloc::memory_provider Provider>
  void release(Provider& provider) noexcept {
    for (std::size_t i = 0; i < levels; ++i)
      if (tables_[i] != nullptr) {
        provider.deallocate({reinterpret_cast<std::byte*>(tables_[i]), bytes_at(i, provider)},
                            provider.page_size());
        tables_[i] = nullptr;
      }
    use({first_, first_log2});
    live_ = 0;
  }

private:
  // Segments start on SegmentBytes, so neither is a base; nor is a stray pointer's masked
  // address, which may be 0.
  static constexpr std::uintptr_t never_used = 1, removed = 2;
  struct entry {
    atomic<std::uintptr_t> base{never_used};
    atomic<std::uintptr_t> word{0}; // written before `base`, whose release publishes it
  };
  struct table {
    entry* entries;
    unsigned log2; // of its number of entries
  };
  static constexpr unsigned first_log2 = 4; // the table inside the map
  // Tables from the provider: each twice the one before, up to one entry in two for every
  // segment there can be (48 address bits on a 64-bit target).
  static constexpr unsigned address_bits = sizeof(void*) == 8 ? 48 : 32;
  static constexpr std::size_t levels =
      address_bits - static_cast<unsigned>(std::countr_zero(SegmentBytes)) + 1 - first_log2;

  static constexpr std::size_t mask(unsigned log2) noexcept { return (std::size_t{1} << log2) - 1; }
  static std::size_t hash(std::uintptr_t base, unsigned log2) noexcept {
    constexpr auto golden = static_cast<std::size_t>(0x9e3779b97f4a7c15u); // 2^64 / phi
    return ((base / SegmentBytes) * golden) >> (sizeof(std::size_t) * CHAR_BIT - log2);
  }
  // current_ is the table's address with its log2 in the low bits, so one load reads both.
  // Tables are aligned to 64 at least.
  [[nodiscard]] table current() const noexcept {
    const std::uintptr_t word = current_.load(std::memory_order_acquire);
    return {reinterpret_cast<entry*>(word & ~std::uintptr_t{63}), static_cast<unsigned>(word & 63)};
  }
  void use(table next) noexcept {
    current_.store(reinterpret_cast<std::uintptr_t>(next.entries) | next.log2,
                   std::memory_order_release);
  }
  // The rest of find, for an entry another was in the way of.
  [[gnu::noinline]] std::uintptr_t search(table at, std::uintptr_t base) const noexcept {
    std::size_t place = hash(base, at.log2);
    for (std::size_t left = farthest_.load(std::memory_order_relaxed) + 1; left > 0; --left) {
      const std::uintptr_t key = at.entries[place].base.load(std::memory_order_acquire);
      if (key == base)
        return at.entries[place].word.load(std::memory_order_relaxed);
      if (key == never_used)
        break;
      place = (place + 1) & mask(at.log2);
    }
    return absent;
  }
  template <class Provider>
  static std::size_t bytes_at(std::size_t level, const Provider& provider) noexcept {
    return alloc::align_up((std::size_t{1} << (first_log2 + 1 + level)) * sizeof(entry),
                           provider.page_size());
  }
  void place(table to, std::uintptr_t base, std::uintptr_t word) noexcept {
    std::size_t place = hash(base, to.log2), steps = 0;
    for (; to.entries[place].base.load(std::memory_order_relaxed) > removed; ++steps)
      place = (place + 1) & mask(to.log2);
    if (steps > farthest_.load(std::memory_order_relaxed))
      farthest_.store(steps, std::memory_order_relaxed); // published with `base`, as `word` is
    to.entries[place].word.store(word, std::memory_order_relaxed);
    to.entries[place].base.store(base, std::memory_order_release);
  }
  template <class Provider>
  void grow(Provider& provider) noexcept {
    const table old = current();
    const std::size_t level = old.log2 - first_log2;
    VTR_ASSERT(level < levels); // the last has an entry in two for every segment there can be
    const auto memory = provider.allocate(bytes_at(level, provider), provider.page_size());
    if (!memory) [[unlikely]]
      vtr::out_of_memory("general heap", bytes_at(level, provider));
    const unsigned log2 = old.log2 + 1;
    auto* const entries = reinterpret_cast<entry*>(memory->data());
    for (std::size_t i = 0; i <= mask(log2); ++i)
      ::new (static_cast<void*>(entries + i)) entry;
    tables_[level] = entries;
    for (std::size_t i = 0; i <= mask(old.log2); ++i)
      if (const auto base = old.entries[i].base.load(std::memory_order_relaxed); base > removed)
        place({entries, log2}, base, old.entries[i].word.load(std::memory_order_relaxed));
    use({entries, log2});
  }

  atomic<std::uintptr_t> current_{0}; // current()'s; never 0 once constructed
  atomic<std::size_t> farthest_{0};   // the most steps from its first place any entry was put
  entry* tables_[levels] = {};        // those from the provider, the current one last
  std::size_t live_ = 0; // entries that are neither never_used nor removed; written often, so
                         // apart from current_, which every free reads
  alignas(64) entry first_[std::size_t{1} << first_log2];
};

} // namespace vtr::gheap
