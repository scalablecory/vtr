// A page heap that grows by chunks and gives wholly free ones back (decision 0113 items 3
// and 4, extending 0040 item 2): the system page heap of every build whose
// VTR_ALLOC_PAGE_CHUNK_BYTES is not 0 (pages.hpp).
//
// chunk_page_heap<Sync, Source, ChunkBytes>: tracked runs of 2^o pages and untracked pages,
//   as page_heap (pages.hpp), over chunks of ChunkBytes taken from Source.
//   - Chunks: each aligned to its size; its first page holds its header (the pages of it
//     callers hold, and the side table of links, 4 bytes a page), the rest are pages.
//   - Indexes: a page is named by its index from a base fixed at the first chunk's
//     install, chunk aligned and half the 32-bit index range below that chunk (0 if lower):
//     every chunk within 8 TiB of the first is served, lower ones included; Source giving
//     one outside that window counts as none (the chunk goes back at once). A run's chunk is
//     its index rounded down to the chunk's pages; its link is in that chunk's table.
//   - Growth: a run comes from its order's free stack, else from the current chunk's bump
//     (a compare-and-swap, as page_heap's), else the heap takes a chunk from Source under
//     its lock, carves the run from it and installs it by exchanging the bump word; only
//     the lock's holder installs, so the exchange has no loser, and a bump that raced it
//     fails its compare-and-swap and carves from the new chunk. The old chunk's tail goes
//     to the free stacks, cut into runs aligned to their sizes.
//   - Large runs: a tracked run of more than half a chunk, and an untracked request of
//     more than half a chunk (in size or alignment), go to Source directly, under the lock;
//     a tracked one goes back to Source on deallocate.
//   - Give-back: deallocate lowers the chunk's held count, then pushes the run. Who lowers
//     it to 0 pushes under the lock and looks at the chunk: where the heap has no other
//     chunk that nobody holds a page of (its spare), the chunk becomes the spare. Else it
//     can go back: the heap takes every order's stack (one read-modify-write each, which
//     bumps the head's tag) and counts the chunk's pages found. All of them found means no
//     one is popping or pushing any: its runs are dropped and it goes back to Source. Every
//     other run goes back on its stack, as one chain per order. A pop that raced the take
//     finds its stack empty and takes fresh pages (a transient overdraw). When another
//     thread has lowered the count and not pushed its run yet, or is putting warm runs back,
//     the chunk isn't found whole and stays, until a run of it is used and freed again: that
//     is a chunk for each such race at most, and its runs serve the next allocations.
//     A pop that read a head before the take may read a link in a chunk already given
//     back; its compare-and-swap then fails on the tag, so Source must leave a chunk it
//     took back readable (hosted: the pages are released, not unmapped). The current
//     chunk (the bump's) is never given back; an empty one may be the spare.
//   - Cold runs: where Source can take memory back from under a free run (cooling_source), free
//     runs of 16 KiB and more are warm or cold. Cold ones have no memory until somebody writes to
//     them: they were never used, or Source has cooled them. An allocation takes a warm one first.
//     A few of each size stay warm (warm_runs), so that a load that is steady cools nothing; a
//     deallocate that makes them a quarter more cools what is over, 32 at most, neighbors in one
//     call. It pops those first, so nobody else can have a run that is being cooled, and no lock is
//     held meanwhile; the warm_runs freed last are popped before them and put back.
//   - Waves: a load that takes hundreds of runs, frees them and takes them again would have them
//     cooled and faulted in at every wave. So as many as lost their memory, by themselves or with
//     their chunk, and are taken again may stay warm the next time (warm_counts::more, at most
//     most_waves bytes of them), and while there are more no chunk goes back for a free of that
//     order. One burst is thus given back at once, and a wave keeps its memory from the second
//     time on. After twice as many frees as runs may stay, no more may stay than the load used in
//     that time: the most warm ones there were less the fewest. A program that frees nothing more
//     keeps them: the heap has no clock.
//   - The lock: a spin lock serializing Source's calls (take and give back) and the
//     give-back's walk of the stacks; never held in an interrupt handler or across a
//     co_await, and nothing under it allocates. With `local` it compiles to nothing.
//   Where Source has no chunk the program ends, once the lock is free again: the panic may
//   print, and what prints may want pages.
//   Pointers are 64 bits wide (the index takes 32 bits of a head, the tag 32).
// provider_chunks<P>: a Source over a memory_provider (a test's span_provider, a
//   platform's region_provider).
#pragma once

#include <atomic>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/provider.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::alloc {

// Where a chunk_page_heap takes chunks: take(bytes, align) returns `bytes` (a multiple of
// the chunk) aligned to `align` (a power of two, at least a chunk), or nullptr when it has
// none; give(p, bytes) takes back what take returned, whole, or one chunk of it. Called
// only under the heap's lock. A chunk given back must stay readable (chunk_page_heap's
// header comment, give-back).
template <class S>
concept chunk_source = requires(S& s, void* p, std::size_t n) {
  { s.take(n, n) } noexcept -> std::same_as<void*>;
  { s.give(p, n) } noexcept -> std::same_as<void>;
};
// One that can also take the memory of free pages back while their chunk stays: after cool(p,
// bytes) they can be read and written as before, and what they held is lost. Called without the
// heap's lock, by several threads at once, for pages that nobody else has.
template <class S>
concept cooling_source = chunk_source<S> && requires(S& s, void* p, std::size_t n) {
  { s.cool(p, n) } noexcept -> std::same_as<void>;
};

// A chunk_source over a provider, which must outlive it.
template <memory_provider P>
class provider_chunks {
public:
  constexpr provider_chunks() noexcept = default;
  explicit provider_chunks(P& provider) noexcept : provider_(&provider) {}
  void* take(std::size_t bytes, std::size_t align) noexcept {
    auto got = provider_->allocate(bytes, align);
    return got ? got->data() : nullptr;
  }
  void give(void* chunk, std::size_t bytes) noexcept {
    provider_->deallocate({static_cast<std::byte*>(chunk), bytes}, page_bytes);
  }

private:
  P* provider_ = nullptr;
};

// What a chunk_page_heap holds and has given back.
struct chunk_heap_stats {
  std::size_t chunks = 0;     // chunks held now (the large runs not counted)
  std::size_t given_back = 0; // chunks given back to Source since construction
};

// Where the pages of the chunks a chunk_page_heap holds are now (chunk_page_heap::gauge), in
// pages: taken = held + free + one header page a chunk. The runs above half a chunk, taken
// from Source directly and given back on free, are in none of them (a count of those would
// cost every heap a field and an add).
struct page_gauge {
  std::size_t taken = 0; // the pages of the chunks held: chunks * chunk_pages
  std::size_t held = 0;  // of those, held by callers (tracked runs and untracked pages)
  std::size_t free = 0;  // of those, free: on the free stacks or past the current chunk's bump
};

// The page heap over chunks taken from Source as it grows (this header's comment).
template <class Sync, chunk_source Source, std::size_t ChunkBytes>
class chunk_page_heap {
  static_assert(sizeof(void*) == 8, "chunk_page_heap packs a 32-bit index and tag in a word");
  static_assert(is_pow2(ChunkBytes) && ChunkBytes >= 8 * page_bytes);
  using word = std::uintptr_t;
  static constexpr word index_mask = (word{1} << 32) - 1;
  static constexpr word tag_one = word{1} << 32;
  static constexpr word no_page = index_mask; // what pop and fresh return for none

public:
  static constexpr std::size_t chunk_bytes = ChunkBytes;
  static constexpr std::size_t chunk_pages = ChunkBytes / page_bytes;
  static constexpr std::size_t data_pages = chunk_pages - 1; // all but the header page
  // Orders 0 to chunk_orders - 1 (runs of up to half a chunk) come from chunks; larger ones
  // up to `orders` - 1 from Source directly.
  static constexpr unsigned chunk_orders = static_cast<unsigned>(std::bit_width(chunk_pages)) - 1;
  static constexpr unsigned orders = 32;
  // Whether runs of this order are warm or cold.
  [[nodiscard]] static constexpr bool cools(unsigned order) noexcept {
    return cooling_source<Source> && order >= 2 && order < chunk_orders;
  }
  // How many free runs of an order that cools stay warm: 64, and no more than 4 MiB of them, but
  // four of any size. What 64 cost a server whose 2,000 secure connections are busy for a second
  // and quiet for two, again and again, on Linux: 0.4 % of a processor, and 1.1 % when all others
  // are busy. Both are computed, from counted calls and page faults and the price of each.
  [[nodiscard]] static constexpr unsigned warm_runs(unsigned order) noexcept {
    const std::size_t fit = (std::size_t{4} << 20) / (page_bytes << order);
    return fit < 4 ? 4 : fit > 64 ? 64 : static_cast<unsigned>(fit);
  }

  // The most that waves keep warm of one order beyond warm_runs, in bytes.
  static constexpr std::size_t most_waves = std::size_t{64} << 20;

  constexpr chunk_page_heap() noexcept = default; // Source default constructed
  explicit chunk_page_heap(Source source) noexcept : source_(source) {}
  chunk_page_heap(const chunk_page_heap&) = delete;
  chunk_page_heap& operator=(const chunk_page_heap&) = delete;

  // Tracked: a run of 2^page_order(bytes, align) pages aligned to its size.
  void* allocate(std::size_t bytes, std::size_t align = natural) noexcept {
    VTR_ASSERT(valid_alignment(align));
    return allocate_order(page_order(bytes, align));
  }
  // `run` and the size and alignment given to allocate.
  void deallocate(void* run, std::size_t bytes, std::size_t align = natural) noexcept {
    deallocate_order(run, page_order(bytes, align));
  }
  // The same, with the order computed by the caller.
  void* allocate_order(unsigned order) noexcept {
    if (order >= orders) [[unlikely]]
      out_of_memory("page heap", page_order_bytes(order));
    const std::size_t run = std::size_t{1} << order;
    if (order >= chunk_orders)
      return take_direct(run * page_bytes, run * page_bytes);
    word i = pop_free(order);
    if (i == no_page)
      i = fresh(run, run);
    if (i == no_page)
      i = grow(order, run, run);
    if (i == no_page) [[unlikely]]
      out_of_memory("page heap", run * page_bytes);
    header_of(i).held.fetch_add(static_cast<std::uint32_t>(run), std::memory_order_relaxed);
    return page(i);
  }
  void deallocate_order(void* run, unsigned order) noexcept;

  // Untracked: ceil(bytes / page) pages aligned to `align` (a power of two; at least a
  // page), never given back. Their chunk is never given back either.
  void* allocate_untracked(std::size_t bytes, std::size_t align = page_bytes) noexcept;

  [[nodiscard]] static constexpr std::size_t page_size() noexcept { return page_bytes; }
  [[nodiscard]] chunk_heap_stats stats() const noexcept {
    return {chunks_.load(std::memory_order_relaxed), given_back_.load(std::memory_order_relaxed)};
  }
  // The pages taken, held and free now, read on demand: a walk of the free stacks (a page
  // count, bounded by the pages held in chunks), nothing counted on allocate or free. Exact
  // while no other thread or CPU allocates or frees; otherwise a snapshot that may be off by
  // the runs moved during the walk.
  [[nodiscard]] page_gauge gauge() const noexcept;

private:
  using counter = typename Sync::template atomic<std::uint32_t>;
  // A chunk's first page. The links are plain words read and written as atomics
  // (load_link, store_link), so installing a chunk writes none of them: a pop that read a
  // stale head may be reading one.
  struct header {
    counter held{0};                  // pages callers hold (tracked runs and untracked pages)
    std::uint32_t links[chunk_pages]; // a free run's next run (index + 1; 0 ends the stack)
  };
  static_assert(sizeof(header) <= page_bytes, "a chunk's header and side table fit its page");
  // Indexes below the first chunk's: half the range, chunk aligned.
  static constexpr word window_below = (word{1} << 31) * page_bytes;
  static_assert(window_below % ChunkBytes == 0);

  // The spin lock (nothing with `local`).
  struct spin {
    std::atomic<bool> held{false};
    void lock() noexcept {
      while (held.exchange(true, std::memory_order_acquire))
        while (held.load(std::memory_order_relaxed)) {
        }
    }
    void unlock() noexcept { held.store(false, std::memory_order_release); }
  };
  struct no_lock {
    static void lock() noexcept {}
    static void unlock() noexcept {}
  };
  using lock_type = std::conditional_t<Sync::is_concurrent, spin, no_lock>;
  struct guard {
    explicit guard(lock_type& held) noexcept : lock(held) { lock.lock(); }
    ~guard() { lock.unlock(); }
    guard(const guard&) = delete;
    guard& operator=(const guard&) = delete;
    lock_type& lock;
  };

  [[nodiscard]] std::byte* page(word i) const noexcept {
    return reinterpret_cast<std::byte*>(base_ + i * page_bytes);
  }
  [[nodiscard]] static constexpr word chunk_of(word i) noexcept {
    return i & ~word{chunk_pages - 1};
  }
  [[nodiscard]] header& header_of(word i) const noexcept {
    return *std::launder(reinterpret_cast<header*>(page(chunk_of(i))));
  }
  [[nodiscard]] word load_link(word i) const noexcept {
    std::uint32_t& w = header_of(i).links[i % chunk_pages];
    if constexpr (Sync::is_concurrent)
      return std::atomic_ref<std::uint32_t>(w).load(std::memory_order_relaxed);
    else
      return w;
  }
  void store_link(word i, word next) const noexcept {
    std::uint32_t& w = header_of(i).links[i % chunk_pages];
    if constexpr (Sync::is_concurrent)
      std::atomic_ref<std::uint32_t>(w).store(static_cast<std::uint32_t>(next),
                                              std::memory_order_relaxed);
    else
      w = static_cast<std::uint32_t>(next);
  }

  // The free stacks: one for each order, whose runs are warm where the order cools, and then one of
  // cold runs for each order.
  static constexpr unsigned stacks = cooling_source<Source> ? 2 * chunk_orders : chunk_orders;
  [[nodiscard]] static constexpr unsigned order_of(unsigned stack) noexcept {
    return stack % chunk_orders;
  }
  // How many runs each warm stack has; for a moment wrong, and then also negative, while another
  // thread pushes or pops.
  struct warm_counts {
    using count = typename Sync::template atomic<std::int32_t>;
    count of[chunk_orders]{};
    // Waves (this header's comment): how many may stay warm beyond warm_runs; how many lost
    // their memory and were not taken again yet; the fewest and the most warm ones since the last
    // look; and the frees since then, counted while `more` isn't 0. Threads that write at once may
    // lose a step: it is a matter of when, not of whose a run is.
    count more[chunk_orders]{}, lost[chunk_orders]{}, least[chunk_orders]{},
        highest[chunk_orders]{}, frees[chunk_orders]{};
  };
  struct no_counts {};

  // A free run of the order, a warm one first.
  word pop_free(unsigned order) noexcept {
    const word i = pop(order);
    if constexpr (cooling_source<Source>) {
      if (cools(order)) {
        if (i == no_page) {
          const word cold = pop(order + chunk_orders);
          if (cold != no_page)
            taken_again(order, 1);
          return cold;
        }
        const int left = warm_.of[order].fetch_sub(1, std::memory_order_relaxed) - 1;
        if (left < warm_.least[order].load(std::memory_order_relaxed))
          warm_.least[order].store(left, std::memory_order_relaxed);
      }
    }
    return i;
  }
  void taken_again(unsigned order, int runs) noexcept
    requires cooling_source<Source>;
  void look_at_waves(unsigned order, int warm) noexcept
    requires cooling_source<Source>;
  void cool_surplus(unsigned order, unsigned surplus) noexcept
    requires cooling_source<Source>;

  // Of stack `o`, as push and take_all.
  word pop(unsigned o) noexcept;
  void push(unsigned o, word i) noexcept { push_chain(o, i, i); }
  void push_chain(unsigned o, word first, word last) noexcept;
  word take_all(unsigned o) noexcept;
  word fresh(std::size_t count, std::size_t align_pages) noexcept;
  word grow(unsigned o, std::size_t count, std::size_t align_pages) noexcept;
  void recycle(word i, word end) noexcept;
  void give_back(word chunk) noexcept; // under the lock
  void* take_direct(std::size_t bytes, std::size_t align) noexcept;

  [[no_unique_address]] Source source_{};
  [[no_unique_address]] lock_type lock_{};
  word base_ = 0;      // the address of index 0; set at the first install, under the lock
  bool based_ = false; // base_ set
  // A chunk (its first index) last found wholly free, or 0 (no chunk has index 0: the
  // window refuses one at base_), so the heap is zero-initialized. Under the lock.
  word spare_ = 0;
  // The bump: the current chunk's next fresh page (index; at least the chunk's first + 1,
  // at most its first + chunk_pages), or 0 before the first install.
  typename Sync::template atomic<word> bump_{0};
  typename Sync::template atomic<word> heads_[stacks]{};
  [[no_unique_address]] std::conditional_t<cooling_source<Source>, warm_counts, no_counts> warm_{};
  typename Sync::template atomic<std::size_t> chunks_{0};
  typename Sync::template atomic<std::size_t> given_back_{0};
};

} // namespace vtr::alloc

#include <vtr/allocators/detail/chunk_heap_impl.hpp>
