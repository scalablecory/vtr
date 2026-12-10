// Bucketed pools (decision 0040).
//
// buckets: 40 size classes from 16 bytes to 32 KiB: 16-byte steps to 128, then four
//   classes per doubling (160, 192, 224, 256, 320, ...). Every class is a multiple of 16,
//   so blocks keep the 16-byte alignment; a request wastes under 25% (under 16 bytes up to
//   128). index(n) is constexpr, so a constant size picks its bucket at compile time:
//   allocate<N>() always, allocate(n) once inlined where n is a constant (a coroutine
//   frame's size, which the language never makes a constant expression, is one in the
//   generated code).
//
// bucket_pool<Source>: one owner, no synchronization. A free list per bucket; an empty
//   list takes a block from Source (an arena, usually); requests over 32 KiB go to `Large`
//   (tracked pages). The destructor returns free-listed blocks to Source when Source can
//   deallocate (an arena source gets its memory back when it is destroyed).
//
// default_pool: the thread-safe singleton, and the default allocator of coroutine frames.
//   Each CPU (each thread, hosted) has its own state: a bucket_pool's free lists over its
//   own arena (the per-CPU arena, `cpu_arena`, unsynchronized, its chunks from untracked
//   pages and aligned to their size), and an inbox. Allocation and a free of the CPU's own
//   block touch only that state: no atomic instruction. A block freed on another CPU is
//   pushed on its owner's inbox (a lock-free stack: compare-and-swap push, and the owner
//   takes the whole list with one exchange, so there is no ABA); the owner merges the
//   inbox into its free lists when a list it allocates from is empty, or on collect().
//   The owner of a block is recorded in the header of the arena chunk holding it, found
//   by masking the block's address.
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
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/panic.hpp>

#ifndef VTR_ALLOC_MAX_CPUS
#define VTR_ALLOC_MAX_CPUS 1
#endif
#ifndef VTR_ALLOC_CPU_CHUNK_BYTES
#define VTR_ALLOC_CPU_CHUNK_BYTES (256 * 1024)
#endif

#if !__STDC_HOSTED__ && VTR_ALLOC_MAX_CPUS > 1
// The platform's index of the running CPU, below VTR_ALLOC_MAX_CPUS.
extern "C" unsigned vtr_cpu_index() noexcept;
#endif

namespace vtr::alloc {

namespace buckets {
inline constexpr std::size_t count = 40;
inline constexpr std::size_t max_bytes = 32768;

// The smallest bucket holding n bytes (n at most max_bytes; 0 counts as 1).
constexpr std::size_t index(std::size_t n) noexcept {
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
} // namespace buckets

struct pool_stats {
  std::uint64_t allocations = 0; // bucketed, from this pool (CPU)
  std::uint64_t frees = 0;       // bucketed, on this pool (CPU): its own or another's block
  std::uint64_t remote_frees = 0; // of those, blocks another CPU owns (sent to its inbox)
  std::uint64_t collected = 0;    // blocks other CPUs returned, merged into the free lists
  std::uint64_t carved = 0;       // blocks taken from the source (the free lists were empty)
  std::uint64_t large = 0;        // requests over the largest bucket, sent to pages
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
          source_.deallocate(p, buckets::size(b));
  }

  void* allocate(std::size_t n) noexcept {
    if (n > buckets::max_bytes)
      return allocate_large(n);
    return allocate_bucket(buckets::index(n));
  }
  void deallocate(void* p, std::size_t n) noexcept {
    if (!p)
      return;
    if (n > buckets::max_bytes)
      return deallocate_large(p, n);
    ++stats_.frees;
    push(buckets::index(n), p);
  }
  template <std::size_t N>
  void* allocate() noexcept {
    if constexpr (N > buckets::max_bytes)
      return allocate_large(N);
    else
      return allocate_bucket(std::integral_constant<std::size_t, buckets::index(N)>::value);
  }
  template <std::size_t N>
  void deallocate(void* p) noexcept {
    deallocate(p, N);
  }

  [[nodiscard]] const pool_stats& stats() const noexcept { return stats_; }

  // For default_pool: the free lists and the source, below the size dispatch.
  void* pop(std::size_t b) noexcept {
    void* p = free_[b];
    if (p)
      free_[b] = *static_cast<void**>(p);
    return p;
  }
  void push(std::size_t b, void* p) noexcept {
    *static_cast<void**>(p) = free_[b];
    free_[b] = p;
  }
  void* carve(std::size_t b) noexcept {
    void* p = source_.allocate(buckets::size(b));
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
  void* allocate_large(std::size_t n) noexcept {
    void* p = large_.allocate(n);
    if (p) {
      ++stats_.large;
      note_size(n);
    } else {
      ++stats_.failures;
    }
    return p;
  }
  void deallocate_large(void* p, std::size_t n) noexcept {
    ++stats_.large_frees;
    large_.deallocate(p, n);
  }
  pool_stats& mutable_stats() noexcept { return stats_; }

private:
  [[no_unique_address]] Source source_;
  [[no_unique_address]] Large large_;
  void* free_[buckets::count] = {};
  pool_stats stats_{};
};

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

using cpu_arena_type = arena<untracked_pages, local>;

struct cpu_state {
  cpu_state() noexcept
      : arena_({}, {.chunk_bytes = cpu_chunk_bytes, .aligned_chunks = true, .owner = this}),
        pool(arena_) {}
  cpu_arena_type arena_;
  bucket_pool<allocator_ref<cpu_arena_type>> pool;
  concurrent::atomic<inbox_node*> inbox{nullptr};
  cpu_state* next_abandoned = nullptr;
};
// The default pool's largest bucket: blocks must come from the per-CPU arena's shared
// chunks (the owner is found from the chunk), which serve at most half a chunk's payload.
// Larger requests go to pages. 32 KiB with the default 256 KiB chunks.
constexpr std::size_t largest_bucket_within(std::size_t limit) noexcept {
  std::size_t best = 0;
  for (std::size_t i = 0; i < buckets::count && buckets::size(i) <= limit; ++i)
    best = buckets::size(i);
  return best;
}
inline constexpr std::size_t pool_max_bytes =
    largest_bucket_within((cpu_chunk_bytes - cpu_arena_type::header_bytes) / 2);
static_assert(pool_max_bytes >= 256, "VTR_ALLOC_CPU_CHUNK_BYTES is too small");

inline cpu_state* new_cpu_state() noexcept {
  void* m = untracked_pages::allocate(sizeof(cpu_state));
  return m ? ::new (m) cpu_state() : nullptr;
}

inline std::size_t drain(cpu_state& s) noexcept {
  inbox_node* n = s.inbox.exchange(nullptr, std::memory_order_acquire);
  std::size_t k = 0;
  while (n) {
    inbox_node* next = n->next;
    s.pool.push(n->bucket, n);
    n = next;
    ++k;
  }
  s.pool.mutable_stats().collected += k;
  return k;
}

inline void send(cpu_state& owner, void* p, std::size_t b) noexcept {
  auto* n = static_cast<inbox_node*>(p);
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
    return nullptr; // the thread is exiting: callers borrow a state instead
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
inline cpu_state*& state_slot() noexcept {
  constinit static cpu_state* states[max_cpus] = {};
  if constexpr (max_cpus == 1)
    return states[0];
  else {
    const unsigned i = vtr_cpu_index();
    VTR_ASSERT(i < max_cpus);
    return states[i];
  }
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

inline void* pool_allocate(std::size_t b) noexcept {
  return with_state([b](cpu_state* s) noexcept -> void* {
    if (!s)
      return nullptr;
    if (void* p = s->pool.pop(b)) [[likely]] {
      ++s->pool.mutable_stats().allocations;
      return p;
    }
    if constexpr (cross_cpu)
      if (s->inbox.load(std::memory_order_relaxed) && drain(*s))
        if (void* p = s->pool.pop(b)) {
          ++s->pool.mutable_stats().allocations;
          return p;
        }
    void* p = s->pool.carve(b);
    s->pool.count(p);
    return p;
  });
}

inline void pool_deallocate(void* p, std::size_t b) noexcept {
  cpu_state* me = current_state();
  if constexpr (cross_cpu) {
    auto* owner = static_cast<cpu_state*>(
        const_cast<void*>(cpu_arena_type::chunk_owner(p, cpu_chunk_bytes)));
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
  me->pool.push(b, p);
}
} // namespace detail

// The thread-safe bucketed pool singleton (see the top of this header).
struct default_pool {
  // Requests up to this size come from buckets; larger ones from tracked pages.
  static constexpr std::size_t max_bucketed = detail::pool_max_bytes;

  static void* allocate(std::size_t n) noexcept {
    if (n > max_bucketed) [[unlikely]]
      return allocate_large(n);
    return detail::pool_allocate(buckets::index(n));
  }
  static void deallocate(void* p, std::size_t n) noexcept {
    if (!p)
      return;
    if (n > max_bucketed) [[unlikely]]
      return deallocate_large(p, n);
    detail::pool_deallocate(p, buckets::index(n));
  }
  // The bucket picked at compile time.
  template <std::size_t N>
  static void* allocate() noexcept {
    if constexpr (N > max_bucketed)
      return allocate_large(N);
    else
      return detail::pool_allocate(std::integral_constant<std::size_t, buckets::index(N)>::value);
  }
  template <std::size_t N>
  static void deallocate(void* p) noexcept {
    if (!p)
      return;
    if constexpr (N > max_bucketed)
      deallocate_large(p, N);
    else
      detail::pool_deallocate(p, std::integral_constant<std::size_t, buckets::index(N)>::value);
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
  friend constexpr bool operator==(default_pool, default_pool) noexcept { return true; }

private:
  static void* allocate_large(std::size_t n) noexcept {
    void* p = pages::allocate(n);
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
  static void deallocate_large(void* p, std::size_t n) noexcept {
    if (detail::cpu_state* s = detail::current_state())
      ++s->pool.mutable_stats().large_frees;
    pages::deallocate(p, n);
  }
};

// The per-CPU arena: this CPU's (thread's) unsynchronized arena, the one default_pool
// carves its blocks from. deallocate does nothing and the memory is never returned: for
// allocations that live as long as the program, or bounded by the caller.
struct cpu_arena {
  static constexpr bool deallocate_is_noop = true;
  static void* allocate(std::size_t n) noexcept {
    return detail::with_state(
        [n](detail::cpu_state* s) noexcept -> void* { return s ? s->arena_.allocate(n) : nullptr; });
  }
  static void deallocate(void*, std::size_t) noexcept {}
  friend constexpr bool operator==(cpu_arena, cpu_arena) noexcept { return true; }
};

static_assert(allocator<default_pool> && is_stateless<default_pool>);
static_assert(allocator<cpu_arena> && deallocate_is_noop<cpu_arena>);

} // namespace vtr::alloc
