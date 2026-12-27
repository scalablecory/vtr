// Bucketed pools (decision 0040).
//
// buckets: 40 size classes from 16 bytes to 32 KiB: 16-byte steps to 128, then four
//   classes per doubling (160, 192, 224, 256, 320, ...); a request wastes under 25% (under
//   16 bytes up to 128) before alignment. A bucket's blocks are aligned to the largest
//   power of two that divides its size, up to 64 bytes (max_align): 16 for 48 or 80, 32
//   for 96 or 160, 64 for 64, 192 and every class from 256 up. A request takes the first
//   bucket that holds it and is aligned enough: with the natural alignment (allocator.hpp)
//   20 bytes take 32 and 100 take 128; with alignof(T) = 8, 100 bytes take 112. Alignments
//   above 64 go to pages. index(n, align) is constexpr, so a constant size and alignment
//   pick the bucket at compile time: allocate<N, A>() always, allocate(n, a) once inlined
//   where both are constants (a coroutine frame's size, which the language never makes a
//   constant expression, is one in the generated code).
//
// bucket_pool<Source>: one owner, no synchronization. A free list per bucket; an empty
//   list takes a block from Source (an arena, usually) at the bucket's alignment; requests
//   over 32 KiB or aligned beyond 64 go to `Large` (tracked pages). The destructor returns
//   free-listed blocks to Source when Source can deallocate (an arena source gets its
//   memory back when it is destroyed).
//
// default_pool: the thread-safe singleton, and the default allocator of coroutine frames.
//   Each CPU (each thread, hosted) has its own state: a bucket_pool's free lists over its
//   own arena (the per-CPU bump, `cpu_bump`, unsynchronized, its chunks from tracked pages
//   and aligned to their size), and an inbox. Allocation and a free of the CPU's own
//   block touch only that state: no atomic instruction. A block freed on another CPU is
//   pushed on its owner's inbox (a lock-free stack: compare-and-swap push, and the owner
//   takes the whole list with one exchange, so there is no ABA); the owner merges the
//   inbox into its free lists when a list it allocates from is empty, or on collect().
//   The owner of a block is recorded in the header of the arena chunk holding it, found
//   by masking the block's address.
//   Memory follows load (decisions 0113 and 0235): each chunk's header counts its blocks
//   out, raised when a block leaves a free list and lowered when one joins (a block sent to
//   another CPU's inbox stays out until that CPU merges it); the chunk being carved counts
//   one more and never empties. An empty chunk is kept as the CPU's one spare, its blocks
//   still on the free lists, unless the spare is held and empty too: then it goes back to
//   the pages, once its blocks are off the free lists. They come off a few at a time as a
//   burst is freed: about once in 128 frees of a chunk, a free moves blocks from the lists
//   to lists in their own chunks' headers (they are "parked"; an allocation takes one before
//   a new block is carved), so a chunk leaves with its blocks and nothing is searched. One
//   free looks at max_free_steps blocks at most, a burst of n at about n in all, and a load
//   that comes and goes by a few thousand blocks at none (park_from). A CPU whose blocks are
//   all back holds its current chunk, the spare and those whose blocks still wait on the
//   lists: a few, however large the burst. A chunk `cpu_bump` carved from never empties.
//   Freestanding: a state per CPU index (vtr_cpu_index(), which the platform defines when
//   VTR_ALLOC_MAX_CPUS > 1; with 1, the default, no index is asked for and no atomic
//   instruction is compiled). Hosted: a state per thread; when a thread exits its state
//   goes on an abandoned list (lock-free) and the next new thread adopts it, inbox and
//   free lists included, so a state's memory is never lost or freed while blocks of it
//   are live.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/detail/chunk_carver.hpp>
#include <vtr/allocators/detail/free_block.hpp>
#include <vtr/allocators/detail/parked_blocks.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/panic.hpp>

#ifndef VTR_ALLOC_CPU_CHUNK_BYTES
#define VTR_ALLOC_CPU_CHUNK_BYTES 262144
#endif

// VTR_ALLOC_MAX_CPUS, VTR_ALLOC_CPU_CHUNK_BYTES and VTR_ALLOC_PAGE_CHUNK_BYTES
// (allocator.hpp) must be the same in every translation unit of a program (review CA-3),
// and are integer literals: they name the configuration. The per-CPU state lives in an
// inline namespace named after them, so two configurations never share (and silently
// replace) each other's definitions, and a type of one passed to code of the other is a
// link error. Freestanding, the pool also refers to a symbol named after them that only
// the platform runtime defines (VTR_ALLOC_DEFINE_CONFIG), so a translation unit built with
// other values fails to link, naming the symbol it lacks.
#define VTR_ALLOC_CONFIG_NAME_(m, c, p) config_cpus##m##_chunk##c##_pages##p
#define VTR_ALLOC_CONFIG_NAME(m, c, p) VTR_ALLOC_CONFIG_NAME_(m, c, p)
#define VTR_ALLOC_CONFIG                                                                           \
  VTR_ALLOC_CONFIG_NAME(VTR_ALLOC_MAX_CPUS, VTR_ALLOC_CPU_CHUNK_BYTES, VTR_ALLOC_PAGE_CHUNK_BYTES)
#define VTR_ALLOC_CONFIG_SYMBOL_(m, c, p) vtr_alloc_config_cpus##m##_chunk##c##_pages##p
#define VTR_ALLOC_CONFIG_SYMBOL_X(m, c, p) VTR_ALLOC_CONFIG_SYMBOL_(m, c, p)
#define VTR_ALLOC_CONFIG_SYMBOL                                                                    \
  VTR_ALLOC_CONFIG_SYMBOL_X(VTR_ALLOC_MAX_CPUS, VTR_ALLOC_CPU_CHUNK_BYTES,                         \
                            VTR_ALLOC_PAGE_CHUNK_BYTES)
// In the platform runtime, once: defines the configuration symbol.
#define VTR_ALLOC_DEFINE_CONFIG extern "C" const char VTR_ALLOC_CONFIG_SYMBOL = 0

#if !__STDC_HOSTED__
extern "C" const char VTR_ALLOC_CONFIG_SYMBOL;
#endif

#if !__STDC_HOSTED__ && VTR_ALLOC_MAX_CPUS > 1
// The platform's index of the running CPU, below VTR_ALLOC_MAX_CPUS.
extern "C" unsigned vtr_cpu_index() noexcept;
#endif

namespace vtr::alloc {

namespace buckets {
inline constexpr std::size_t count = 40;
inline constexpr std::size_t max_bytes = 32768;
inline constexpr std::size_t max_align = 64;
static_assert(max_align >= max_natural_alignment);

// The smallest bucket holding n bytes (n at most max_bytes; 0 counts as 1). Always
// inlined, like index(n, align): a coroutine's frame size becomes a constant only after
// the coroutine is split, later than inlining, so an outlined call would stay a call.
VTR_ALLOC_FORCE_INLINE constexpr std::size_t index(std::size_t n) noexcept {
  if (n <= 128)
    return n == 0 ? 0 : (n + 15) / 16 - 1;
  const auto b = static_cast<std::size_t>(std::bit_width(n - 1)); // 2^(b-1) < n <= 2^b
  return 8 + (b - 8) * 4 + ((n - 1 - (std::size_t{1} << (b - 1))) >> (b - 3));
}
// The block size of bucket i.
constexpr std::size_t size(std::size_t i) noexcept {
  if (i < 8)
    return 16 * (i + 1);
  const std::size_t j = i - 8, b = 8 + j / 4;
  return (std::size_t{1} << (b - 1)) + (j % 4 + 1) * (std::size_t{1} << (b - 3));
}
static_assert(index(max_bytes) == count - 1 && size(count - 1) == max_bytes);

// The alignment of bucket i's blocks.
constexpr std::size_t block_align(std::size_t i) noexcept {
  const std::size_t s = size(i), low = s & (~s + 1);
  return low < max_align ? low : max_align;
}
// Whether a request goes to a bucket at all (else to pages).
constexpr bool bucketed(std::size_t n, std::size_t align, std::size_t limit = max_bytes) noexcept {
  return n <= limit && resolve_alignment(n, align) <= max_align;
}
// The smallest bucket holding n bytes aligned to `align` (natural, or a power of two up
// to max_align; n at most max_bytes). Below 256 bytes it may step past a class or two
// not aligned enough; from 256 up every class is.
VTR_ALLOC_FORCE_INLINE constexpr std::size_t index(std::size_t n, std::size_t align) noexcept {
  const std::size_t a = resolve_alignment(n, align);
  if (a <= alignment)
    return index(n);
  std::size_t i = index(n < a ? a : n);
  while (block_align(i) < a)
    ++i;
  return i;
}
static_assert(block_align(index(max_bytes)) == max_align);
static_assert(index(100, 64) == index(128) && index(130, 64) == index(192) &&
              index(20, 32) == index(32) && index(48, 16) == index(48));
static_assert(index(20, natural) == index(32) && index(100, natural) == index(128) &&
              index(100, 8) == index(112) && index(16, natural) == 0);
} // namespace buckets

struct pool_stats {
  std::uint64_t allocations = 0;  // bucketed, from this pool (CPU)
  std::uint64_t frees = 0;        // bucketed, on this pool (CPU): its own or another's block
  std::uint64_t remote_frees = 0; // of those, blocks another CPU owns (sent to its inbox)
  std::uint64_t collected = 0;    // blocks other CPUs returned, merged into the free lists
  std::uint64_t carved = 0;       // blocks taken from the source (the free lists were empty)
  std::uint64_t large = 0;        // requests sent to pages (too large, or aligned beyond 64)
  std::uint64_t large_frees = 0;  // of those, freed (on this pool, CPU)
  std::uint64_t failures = 0;     // allocations that returned nullptr
  std::uint64_t largest = 0;      // the largest block carved or large request, in bytes
};

template <allocation_source Source, allocator Large = pages>
class bucket_pool {
public:
  explicit bucket_pool(Source source = {}, Large large = {}) noexcept
      : source_(source), large_(large) {}
  bucket_pool(const bucket_pool&) = delete;
  bucket_pool& operator=(const bucket_pool&) = delete;
  ~bucket_pool() {
    if constexpr (allocator<Source> && !vtr::alloc::deallocate_is_noop<Source>)
      for (std::size_t b = 0; b < buckets::count; ++b)
        while (void* p = pop(b))
          source_.deallocate(p, buckets::size(b), buckets::block_align(b));
  }

  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    if (!valid_alignment(align)) [[unlikely]] {
      count(nullptr);
      return nullptr;
    }
    if (!buckets::bucketed(n, align))
      return allocate_large(n, align);
    return allocate_bucket(buckets::index(n, align));
  }
  void deallocate(void* p, std::size_t n, std::size_t align = natural) noexcept {
    if (!p)
      return;
    if (!buckets::bucketed(n, align))
      return deallocate_large(p, n, align);
    ++stats_.frees;
    push(buckets::index(n, align), p);
  }
  template <std::size_t N, std::size_t A = natural>
  void* allocate() noexcept {
    static_assert(valid_alignment(A));
    if constexpr (!buckets::bucketed(N, A))
      return allocate_large(N, A);
    else
      return allocate_bucket(std::integral_constant<std::size_t, buckets::index(N, A)>::value);
  }
  template <std::size_t N, std::size_t A = natural>
  void deallocate(void* p) noexcept {
    static_assert(valid_alignment(A));
    if (!p)
      return;
    if constexpr (!buckets::bucketed(N, A)) {
      deallocate_large(p, N, A);
    } else {
      ++stats_.frees;
      push(std::integral_constant<std::size_t, buckets::index(N, A)>::value, p);
    }
  }

  [[nodiscard]] const pool_stats& stats() const noexcept { return stats_; }

  // For default_pool: the free lists and the source, below the size dispatch.
  void* pop(std::size_t b) noexcept {
    void* p = free_[b];
    if (p)
      free_[b] = pool_detail::next_free(p);
    return p;
  }
  void push(std::size_t b, void* p) noexcept {
    pool_detail::link_free(p, free_[b]);
    free_[b] = p;
  }
  void* carve(std::size_t b) noexcept {
    void* p = source_.allocate(buckets::size(b), buckets::block_align(b));
    if (p) {
      ++stats_.carved;
      note_size(buckets::size(b));
    }
    return p;
  }
  void note_size(std::size_t n) noexcept {
    if (n > stats_.largest)
      stats_.largest = n;
  }
  void* allocate_bucket(std::size_t b) noexcept {
    void* p = pop(b);
    if (!p)
      p = carve(b);
    count(p);
    return p;
  }
  void count(void* p) noexcept {
    if (p)
      ++stats_.allocations;
    else
      ++stats_.failures;
  }
  void* allocate_large(std::size_t n, std::size_t align) noexcept {
    void* p = large_.allocate(n, align);
    if (p) {
      ++stats_.large;
      note_size(n);
    } else {
      ++stats_.failures;
    }
    return p;
  }
  void deallocate_large(void* p, std::size_t n, std::size_t align) noexcept {
    ++stats_.large_frees;
    large_.deallocate(p, n, align);
  }
  pool_stats& mutable_stats() noexcept { return stats_; }
  // The link to the bucket's most recently freed block, or to nullptr.
  void** head(std::size_t bucket) noexcept { return &free_[bucket]; }

private:
  [[no_unique_address]] Source source_;
  [[no_unique_address]] Large large_;
  void* free_[buckets::count] = {};
  pool_stats stats_{};
};

// Everything that depends on the configuration macros (see the top of this header).
inline namespace VTR_ALLOC_CONFIG {
namespace detail {
inline constexpr std::size_t max_cpus = VTR_ALLOC_MAX_CPUS;
inline constexpr std::size_t cpu_chunk_bytes = VTR_ALLOC_CPU_CHUNK_BYTES;
// Whether blocks can be freed on a CPU other than their owner's.
inline constexpr bool cross_cpu = __STDC_HOSTED__ || max_cpus > 1;
static_assert(max_cpus >= 1 && is_pow2(cpu_chunk_bytes));

// A block in an inbox: its link and its bucket, in the block's first bytes.
struct inbox_node {
  inbox_node* next;
  std::size_t bucket;
};

// The buckets of the default pool: its largest block is under half a chunk.
constexpr std::size_t buckets_within(std::size_t limit) noexcept {
  std::size_t n = 0;
  while (n < buckets::count && buckets::size(n) < limit)
    ++n;
  return n;
}
inline constexpr std::size_t bucket_count = buckets_within(cpu_chunk_bytes / 2);
using parking = pool_detail::parking<bucket_count>;

// Counted chunks (chunk_carver.hpp) of tracked pages, so an empty one can go back, each with
// its parked blocks (parked_blocks.hpp) in its header.
using cpu_carver = pool_detail::chunk_carver<pages, local, parking::chunk_blocks>;

// The inbox of a build with one CPU: no block is ever freed on another, so it is empty,
// takes no space and has no atomic instruction (review CA-4). The paths that would use it
// are discarded by `if constexpr (cross_cpu)`.
struct no_inbox {
  static inbox_node* load(std::memory_order) noexcept { return nullptr; }
  static inbox_node* exchange(inbox_node*, std::memory_order) noexcept { return nullptr; }
  static bool compare_exchange_weak(inbox_node*&, inbox_node*, std::memory_order,
                                    std::memory_order) noexcept {
    return true;
  }
};

// How far one free goes to give memory back (park_blocks), in blocks looked at. When a chunk
// has got back count_step blocks: none until the free lists hold more than park_from, so a
// load that comes and goes by no more than that never pays; from then on, while they hold
// more than park_down_to, up to park_step_limit (twice count_step, so the sorting keeps
// ahead of the frees), leaving park_keep blocks at the front of each list, which are the
// likeliest to be in the cache and the next to be taken. When a chunk is empty: up to
// park_empty_limit, more than the lists hold in a burst that has passed park_from.
inline constexpr std::size_t park_from = 4608;
inline constexpr std::size_t park_down_to = 512;
inline constexpr std::size_t park_step_limit = 256;
inline constexpr std::size_t park_keep = 16;
inline constexpr std::size_t park_empty_limit = 1024;

struct cpu_state {
  cpu_state() noexcept
      : carver({}, {.chunk_bytes = cpu_chunk_bytes, .aligned_chunks = true, .owner = this}),
        pool(carver) {}
  cpu_carver carver;
  bucket_pool<allocator_ref<cpu_carver>> pool;
  parking parked; // free blocks moved off pool's lists (park_blocks)
  // The listed blocks above which frees sort: park_from, and park_down_to from the time they
  // begin until an allocation takes a parked block again.
  std::size_t park_above = park_from;
  std::size_t park_bucket = 0; // where park_blocks goes on
  std::size_t park_steps = 0;  // blocks it has looked at since the state was made
  [[no_unique_address]] std::conditional_t<cross_cpu, concurrent::atomic<inbox_node*>, no_inbox>
      inbox{};
#if __STDC_HOSTED__
  cpu_state* next_abandoned = nullptr; // on the abandoned list (an exited thread's state)
#endif
};
// The default pool's largest bucket: blocks must come from the per-CPU arena's shared
// chunks (the owner is found from the chunk), which serve at most half a chunk's payload
// with the padding of the alignment included. Larger requests go to pages. 32 KiB with
// the default 256 KiB chunks.
constexpr std::size_t largest_bucket_within(std::size_t limit) noexcept {
  std::size_t best = 0;
  for (std::size_t i = 0; i < buckets::count && buckets::size(i) <= limit; ++i)
    best = buckets::size(i);
  return best;
}
inline constexpr std::size_t pool_max_bytes = largest_bucket_within(
    (cpu_chunk_bytes - cpu_carver::header_bytes) / 2 - (buckets::max_align - alignment));
static_assert(pool_max_bytes >= 256, "VTR_ALLOC_CPU_CHUNK_BYTES is too small");
static_assert(buckets::block_align(buckets::index(pool_max_bytes)) == buckets::max_align,
              "every request up to pool_max_bytes must find a bucket at or below it");

inline cpu_state* new_cpu_state() noexcept {
#if !__STDC_HOSTED__
  // Once per CPU: refers to the platform's configuration symbol, so an image whose
  // translation units disagree on the configuration does not link (CA-3).
  (void)*static_cast<const volatile char*>(&VTR_ALLOC_CONFIG_SYMBOL);
#endif
  void* m = untracked_pages::allocate(sizeof(cpu_state));
  return m ? ::new (m) cpu_state() : nullptr;
}

// The blocks on s's free lists.
inline std::size_t listed_blocks(cpu_state& s) noexcept {
  const pool_stats& n = s.pool.stats();
  return static_cast<std::size_t>(n.frees - n.remote_frees + n.collected + n.carved -
                                  n.allocations) -
         s.parked.moved();
}

inline bool same_chunk(const void* a, const void* b) noexcept {
  return ((reinterpret_cast<std::uintptr_t>(a) ^ reinterpret_cast<std::uintptr_t>(b)) &
          ~(std::uintptr_t{cpu_chunk_bytes} - 1)) == 0;
}

// The chunk holding `block`, if it is empty and all its blocks are parked: kept as the spare,
// or given back to the pages.
inline void give_back_parked(cpu_state& s, const void* block) noexcept {
  auto& c = cpu_carver::extra<cpu_chunk_bytes>(block);
  if (c.count != cpu_carver::carved_blocks<cpu_chunk_bytes>(block) ||
      cpu_carver::live_blocks<cpu_chunk_bytes>(block) != 0 || s.carver.keep<cpu_chunk_bytes>(block))
    return;
  s.parked.drop(c);
  if constexpr (pool_detail::hides_free_blocks)
    pool_detail::show_block(reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(block) &
                                                    ~(std::uintptr_t{cpu_chunk_bytes} - 1)),
                            cpu_chunk_bytes);
  s.carver.give_back<cpu_chunk_bytes>(block);
}

// Moves blocks off s's free lists to the lists of their own chunks, leaving `keep` at the
// front of each and stopping at `limit` blocks looked at; the next call goes on with the bucket
// this one stopped at. Neighbours on a list that are of one chunk, as blocks freed in the
// order they were taken are, move together. A chunk that is empty goes back once its last
// block has moved. With `only`, a block of an empty chunk, it moves that chunk's blocks,
// passes over the others and stops when the chunk has all of its own.
inline void park_blocks(cpu_state& s, std::size_t keep, std::size_t limit,
                        const void* only = nullptr) noexcept {
  std::size_t steps = 0;
  std::size_t bucket = s.park_bucket;
  std::size_t left = only ? cpu_carver::carved_blocks<cpu_chunk_bytes>(only) -
                                cpu_carver::extra<cpu_chunk_bytes>(only).count
                          : ~std::size_t{0};
  for (std::size_t n = 0; n < bucket_count && left; ++n) {
    void* link = s.pool.head(bucket);
    for (std::size_t i = 0; i < keep && pool_detail::next_free(link); ++i, ++steps)
      link = pool_detail::next_free(link);
    while (pool_detail::next_free(link) && left && steps < limit) {
      void* const first = pool_detail::next_free(link);
      void* last = first;
      void* next = nullptr;
      std::size_t run = 0;
      for (;;) {
        ++run;
        ++steps;
        next = pool_detail::next_free(last);
        if (!next || steps >= limit || !same_chunk(first, next))
          break;
        last = next;
      }
      if (only && !same_chunk(first, only)) {
        link = last;
        continue;
      }
      pool_detail::link_free(link, next);
      left -= run;
      s.parked.park(cpu_carver::extra<cpu_chunk_bytes>(first), bucket, first, last, run);
      give_back_parked(s, first);
    }
    if (steps >= limit)
      break;
    bucket = bucket + 1 < bucket_count ? bucket + 1 : 0;
  }
  s.park_bucket = bucket;
  s.park_steps += steps;
}

// The count of the chunk holding `block` reached 0 (chunk_carver.hpp, "Counted chunks").
// While the chunk has blocks out, this is the time to sort some of the free blocks by chunk;
// when it is empty it is kept as the spare, or goes back to the pages as soon as its blocks
// are all parked: at once, unless more blocks than the limit wait on the lists, and then in
// one of the calls to come. A block freed on another CPU counts as out until drain takes it
// from the inbox, so no inbox holds a pointer into a chunk given back.
[[gnu::cold, gnu::noinline]] inline void count_ran_out(cpu_state& s, const void* block) noexcept {
  const bool empty = cpu_carver::recount<cpu_chunk_bytes>(block);
  if (empty) {
    if (s.carver.keep<cpu_chunk_bytes>(block))
      return;
    if (cpu_carver::extra<cpu_chunk_bytes>(block).count ==
        cpu_carver::carved_blocks<cpu_chunk_bytes>(block))
      return give_back_parked(s, block);
  } else if (listed_blocks(s) <= s.park_above) {
    return;
  }
  // A wave a little larger than the spare, and no burst: the lists hold few blocks but this
  // chunk's, so the others stay on them for the next wave.
  if (const std::size_t listed = listed_blocks(s);
      empty && s.park_above == park_from && listed <= park_empty_limit &&
      listed <= 2 * cpu_carver::carved_blocks<cpu_chunk_bytes>(block))
    return park_blocks(s, 0, park_empty_limit, block);
  s.park_above = park_down_to;
  park_blocks(s, empty ? 0 : park_keep, empty ? park_empty_limit : park_step_limit);
}

// Block p of bucket b back on its owner s's free list.
inline void free_own(cpu_state& s, void* p, std::size_t b) noexcept {
  if constexpr (pool_detail::hides_free_blocks)
    pool_detail::hide_block(p, buckets::size(b));
  s.pool.push(b, p);
  if (cpu_carver::count_freed<cpu_chunk_bytes>(p)) [[unlikely]]
    count_ran_out(s, p);
}

// After s's carver gave out a block: `was` is the chunk that was current before. One that it
// has left with no block out is empty now.
inline void carved_from(cpu_state& s, const void* was) noexcept {
  if (was != s.carver.current_chunk() && was && cpu_carver::live_blocks<cpu_chunk_bytes>(was) == 0)
      [[unlikely]]
    count_ran_out(s, was);
}

inline std::size_t drain(cpu_state& s) noexcept {
  inbox_node* n = s.inbox.exchange(nullptr, std::memory_order_acquire);
  std::size_t k = 0;
  while (n) {
    inbox_node* next = n->next;
    ++s.pool.mutable_stats().collected;
    free_own(s, n, n->bucket);
    n = next;
    ++k;
  }
  return k;
}

// allocate_on's slow path: the blocks other CPUs sent back, the parked ones, then s's
// carver.
[[gnu::noinline]] inline void* allocate_slow(cpu_state& s, std::size_t b) noexcept {
  if constexpr (cross_cpu)
    if (s.inbox.load(std::memory_order_relaxed) && drain(s))
      if (void* p = s.pool.pop(b)) {
        if constexpr (pool_detail::hides_free_blocks)
          pool_detail::show_block(p, buckets::size(b));
        cpu_carver::count_taken<cpu_chunk_bytes>(p);
        ++s.pool.mutable_stats().allocations;
        return p;
      }
  if (void* p = s.parked.take(b)) {
    if constexpr (pool_detail::hides_free_blocks)
      pool_detail::show_block(p, buckets::size(b));
    s.park_above = park_from; // the load grows again
    cpu_carver::count_taken_again<cpu_chunk_bytes>(p);
    ++s.pool.mutable_stats().allocations;
    return p;
  }
  // The bucket's size and alignment are rounded already: the carver's bump directly, not
  // through its allocate's checks.
  const std::size_t size = buckets::size(b);
  const void* was = s.carver.current_chunk();
  void* p = s.carver.allocate_rounded(size, buckets::block_align(b));
  carved_from(s, was);
  if (p) {
    ++s.pool.mutable_stats().carved;
    s.pool.note_size(size);
  }
  s.pool.count(p);
  return p;
}

// A block of bucket b from s: its free list, else allocate_slow.
VTR_ALLOC_FORCE_INLINE inline void* allocate_on(cpu_state& s, std::size_t b) noexcept {
  if (void* p = s.pool.pop(b)) [[likely]] {
    if constexpr (pool_detail::hides_free_blocks)
      pool_detail::show_block(p, buckets::size(b));
    cpu_carver::count_taken<cpu_chunk_bytes>(p);
    ++s.pool.mutable_stats().allocations;
    return p;
  }
  return allocate_slow(s, b);
}

inline void send(cpu_state& owner, void* p, std::size_t b) noexcept {
  auto* n = static_cast<inbox_node*>(p);
  if constexpr (pool_detail::hides_free_blocks) // but for the node, which the owner reads
    pool_detail::hide_block(n + 1, buckets::size(b) - sizeof(inbox_node));
  n->bucket = b;
  n->next = owner.inbox.load(std::memory_order_relaxed);
  while (!owner.inbox.compare_exchange_weak(n->next, n, std::memory_order_release,
                                            std::memory_order_relaxed)) {
  }
}

#if __STDC_HOSTED__
// Abandoned states of exited threads: a push-only lock-free list, taken whole by exchange.
inline concurrent::atomic<cpu_state*> abandoned{nullptr};
inline thread_local cpu_state* tls_state = nullptr; // constant-initialized: no guard
inline thread_local bool tls_exited = false;

inline void push_abandoned(cpu_state* first, cpu_state* last) noexcept {
  last->next_abandoned = abandoned.load(std::memory_order_relaxed);
  while (!abandoned.compare_exchange_weak(last->next_abandoned, first, std::memory_order_release,
                                          std::memory_order_relaxed)) {
  }
}
inline cpu_state* adopt() noexcept {
  cpu_state* s = abandoned.exchange(nullptr, std::memory_order_acquire);
  if (!s)
    return nullptr;
  if (cpu_state* rest = s->next_abandoned) {
    cpu_state* last = rest;
    while (last->next_abandoned)
      last = last->next_abandoned;
    push_abandoned(rest, last);
  }
  s->next_abandoned = nullptr;
  return s;
}
inline void abandon(cpu_state* s) noexcept { push_abandoned(s, s); }

struct thread_exit {
  bool armed = false;
  thread_exit() noexcept = default;
  thread_exit(const thread_exit&) = delete;
  thread_exit& operator=(const thread_exit&) = delete;
  ~thread_exit() {
    if (cpu_state* s = tls_state) {
      tls_state = nullptr;
      abandon(s);
    }
    tls_exited = true;
  }
};
inline thread_local thread_exit tls_exit;

[[gnu::noinline]] inline cpu_state* attach() noexcept {
  if (tls_exited)
    return nullptr;      // the thread is exiting: callers borrow a state instead
  tls_exit.armed = true; // registers the exit hook
  cpu_state* s = adopt();
  if (!s)
    s = new_cpu_state();
  tls_state = s;
  return s;
}
// The running thread's state; nullptr once the thread is exiting, or out of memory.
inline cpu_state* this_state() noexcept {
  if (cpu_state* s = tls_state) [[likely]]
    return s;
  return attach();
}
inline cpu_state* current_state() noexcept { return tls_state; }
#else
inline cpu_state*& state_at(std::size_t i) noexcept {
  constinit static cpu_state* states[max_cpus] = {};
  return states[i];
}
inline cpu_state*& state_slot() noexcept {
#if VTR_ALLOC_MAX_CPUS == 1
  return state_at(0);
#else
  const unsigned i = vtr_cpu_index();
  VTR_ASSERT(i < max_cpus);
  return state_at(i);
#endif
}
inline cpu_state* this_state() noexcept {
  cpu_state*& slot = state_slot();
  if (!slot) [[unlikely]]
    slot = new_cpu_state();
  return slot;
}
inline cpu_state* current_state() noexcept { return state_slot(); }
#endif

// Runs f(state) on this CPU's state; on a thread that is exiting (hosted), on a state
// borrowed from the abandoned list for the call.
template <class F>
inline auto with_state(F f) noexcept {
  cpu_state* s = this_state();
#if __STDC_HOSTED__
  if (!s && tls_exited) [[unlikely]] {
    s = adopt();
    if (!s)
      s = new_cpu_state();
    if (!s)
      return f(static_cast<cpu_state*>(nullptr));
    auto r = f(s);
    abandon(s);
    return r;
  }
#endif
  return f(s);
}

// pool_allocate's path with no state at hand: the thread's (CPU's) first allocation makes
// its state; a thread that is exiting borrows one (with_state).
[[gnu::noinline]] inline void* pool_allocate_unattached(std::size_t b) noexcept {
  if (cpu_state* s = this_state())
    return allocate_on(*s, b);
#if __STDC_HOSTED__
  return with_state(
      [b](cpu_state* s) noexcept -> void* { return s ? allocate_on(*s, b) : nullptr; });
#else
  return nullptr; // no pages for the CPU's state
#endif
}

// Out of line: one copy, not one in every coroutine's operator new. A leaf when the state
// exists and the free list holds a block (the rest are tail calls), so it saves no
// registers.
[[gnu::noinline]] inline void* pool_allocate(std::size_t b) noexcept {
  if (cpu_state* s = current_state()) [[likely]]
    return allocate_on(*s, b);
  return pool_allocate_unattached(b);
}

inline void pool_deallocate(void* p, std::size_t b) noexcept {
  cpu_state* me = current_state();
  if constexpr (cross_cpu) {
    auto* owner =
        static_cast<cpu_state*>(const_cast<void*>(cpu_carver::chunk_owner(p, cpu_chunk_bytes)));
    if (owner != me) [[unlikely]] {
      if (me) {
        ++me->pool.mutable_stats().frees;
        ++me->pool.mutable_stats().remote_frees;
      }
      send(*owner, p, b);
      return;
    }
  }
  ++me->pool.mutable_stats().frees;
  free_own(*me, p, b);
}
} // namespace detail

#ifdef VTR_ALLOC_TEST_REFUSES
// Whether default_pool refuses the request being made. Only in a test program built with
// vtr_test's REFUSES_NTH, which defines the macro; testing/refuse_nth.hpp has the body.
bool test_refuses() noexcept;
#endif

// The thread-safe bucketed pool singleton (see the top of this header).
struct default_pool {
  // Requests up to this size (and aligned to at most 64) come from buckets; others from
  // tracked pages.
  static constexpr std::size_t max_bucketed = detail::pool_max_bytes;

  // Always inlined, so that where the size is a constant in the generated code (a
  // coroutine frame's, in its operator new and delete) the bucket is chosen at compile
  // time (review CA-10: out of line, every frame free computed it).
  VTR_ALLOC_FORCE_INLINE static void* allocate(std::size_t n,
                                               std::size_t align = natural) noexcept {
#ifdef VTR_ALLOC_TEST_REFUSES
    if (test_refuses())
      return nullptr;
#endif
    if (!valid_alignment(align)) [[unlikely]]
      return nullptr;
    if (!buckets::bucketed(n, align, max_bucketed)) [[unlikely]]
      return allocate_large(n, align);
    return detail::pool_allocate(buckets::index(n, align));
  }
  VTR_ALLOC_FORCE_INLINE static void deallocate(void* p, std::size_t n,
                                                std::size_t align = natural) noexcept {
    if (!p)
      return;
    if (!buckets::bucketed(n, align, max_bucketed)) [[unlikely]]
      return deallocate_large(p, n, align);
    detail::pool_deallocate(p, buckets::index(n, align));
  }
  // The bucket picked at compile time.
  template <std::size_t N, std::size_t A = natural>
  static void* allocate() noexcept {
    static_assert(valid_alignment(A));
#ifdef VTR_ALLOC_TEST_REFUSES
    if (test_refuses())
      return nullptr;
#endif
    if constexpr (!buckets::bucketed(N, A, max_bucketed))
      return allocate_large(N, A);
    else
      return detail::pool_allocate(
          std::integral_constant<std::size_t, buckets::index(N, A)>::value);
  }
  template <std::size_t N, std::size_t A = natural>
  static void deallocate(void* p) noexcept {
    static_assert(valid_alignment(A));
    if (!p)
      return;
    if constexpr (!buckets::bucketed(N, A, max_bucketed))
      deallocate_large(p, N, A);
    else
      detail::pool_deallocate(p, std::integral_constant<std::size_t, buckets::index(N, A)>::value);
  }

  // Merges the blocks other CPUs freed into this CPU's free lists now (allocation does it
  // when a list is empty); returns how many.
  static std::size_t collect() noexcept {
    if constexpr (detail::cross_cpu) {
      detail::cpu_state* s = detail::current_state();
      return s ? detail::drain(*s) : 0;
    }
    return 0;
  }
  // This CPU's (thread's) counters; zero before its first allocation.
  static pool_stats stats() noexcept {
    detail::cpu_state* s = detail::current_state();
    return s ? s->pool.stats() : pool_stats{};
  }
#if !__STDC_HOSTED__
  // Makes CPU `cpu`'s state and takes its first arena chunk now, before the CPU runs, so
  // a CPU that could not have its memory is not started instead of panicking at its first
  // frame. False when the pages are short (or `cpu` is not below VTR_ALLOC_MAX_CPUS). Only
  // while the CPU is not running: its state is unsynchronized.
  static bool prepare_cpu(std::size_t cpu) noexcept {
    if (cpu >= detail::max_cpus)
      return false;
    detail::cpu_state*& slot = detail::state_at(cpu);
    if (!slot)
      slot = detail::new_cpu_state();
    if (!slot)
      return false;
    void* p = detail::allocate_on(*slot, 0);
    if (!p)
      return false;
    ++slot->pool.mutable_stats().frees;
    detail::free_own(*slot, p, 0);
    return true;
  }
#endif
  // This CPU's (thread's) arena chunks: held now (the current chunk and the spare
  // included), and given back to the pages since its state was made.
  struct chunk_counts {
    std::size_t held = 0;
    std::size_t given_back = 0;
    std::size_t steps = 0; // free blocks looked at so far, to give chunks back
  };
  static chunk_counts chunks() noexcept {
    detail::cpu_state* s = detail::current_state();
    return s ? chunk_counts{s->carver.chunks(), s->carver.given_back(), s->park_steps}
             : chunk_counts{};
  }
  // The most `steps` that one free adds.
  static constexpr std::size_t max_free_steps = detail::park_empty_limit;

private:
  static void* allocate_large(std::size_t n, std::size_t align) noexcept {
    void* p = pages::allocate(n, align);
    if (detail::cpu_state* s = detail::current_state()) {
      if (p) {
        ++s->pool.mutable_stats().large;
        s->pool.note_size(n);
      } else {
        ++s->pool.mutable_stats().failures;
      }
    }
    return p;
  }
  static void deallocate_large(void* p, std::size_t n, std::size_t align) noexcept {
    if (detail::cpu_state* s = detail::current_state())
      ++s->pool.mutable_stats().large_frees;
    pages::deallocate(p, n, align);
  }
};

// The per-CPU bump: this CPU's (thread's) unsynchronized chunk carver, the one default_pool
// carves its blocks from. deallocate does nothing and the memory is never returned: for
// allocations that live as long as the program, or bounded by the caller. Not a
// per-request arena (that is alloc::arena, vtr/arena/arena.hpp).
struct cpu_bump {
  static constexpr bool deallocate_is_noop = true;
  static void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    return detail::with_state([n, align](detail::cpu_state* s) noexcept -> void* {
      if (!s)
        return nullptr;
      const void* was = s->carver.current_chunk();
      void* p = s->carver.allocate(n, align);
      detail::carved_from(*s, was);
      return p;
    });
  }
  template <std::size_t N, std::size_t A = natural>
  static void* allocate() noexcept {
    return detail::with_state([](detail::cpu_state* s) noexcept -> void* {
      if (!s)
        return nullptr;
      const void* was = s->carver.current_chunk();
      void* p = s->carver.template allocate<N, A>();
      detail::carved_from(*s, was);
      return p;
    });
  }
  static void deallocate(void*, std::size_t, std::size_t = natural) noexcept {}
  template <std::size_t N, std::size_t A = natural>
  static void deallocate(void*) noexcept {}
  friend constexpr bool operator==(cpu_bump, cpu_bump) noexcept { return true; }
};

static_assert(allocator<default_pool> && is_stateless<default_pool>);
static_assert(allocator<cpu_bump> && deallocate_is_noop<cpu_bump>);
static_assert(has_static_allocate<default_pool, 64, 64> &&
              has_static_deallocate<default_pool, 64, 64>);

} // namespace VTR_ALLOC_CONFIG
} // namespace vtr::alloc
