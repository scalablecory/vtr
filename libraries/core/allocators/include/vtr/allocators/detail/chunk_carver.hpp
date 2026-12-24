// default_pool's chunk carver (decision 0040; pool.hpp is its one user): chunks taken from
// `Source` (tracked pages by default) and handed out by a bump pointer; deallocate does
// nothing, and the destructor returns every chunk to the source (nothing, when the source
// cannot deallocate). Thread-safe with `concurrent` (the default), lock-free; `local` gives
// the same carver for one owner with no atomic instructions (the per-CPU state's, in
// pool.hpp). A detail of the pool, not a per-request arena: that is `vtr::arena`'s
// `alloc::arena` (decision 0114).
//
// Concurrent allocation: the current chunk's `used` offset is advanced by compare-and-swap;
// an allocation that does not fit installs another chunk with a compare-and-swap on
// `current`, taking its own allocation from that chunk first (no one else sees it yet). A
// thread that loses the race keeps its allocation in the chunk it made and offers the
// chunk as the spare for the next installation; when a spare is already offered, or a
// spare taken turns out too full, the chunk is retired (it stays on the chunk list, its
// tail unused: counted in retired()). Every chunk is pushed on the list the destructor
// walks (push-only, so no ABA). Requests over half a chunk's payload get a chunk of their
// own, never made current.
//
// Alignment: the bump pointer is only 16-aligned; a request aligned beyond it starts after
// exactly the padding its address needs (prepadding), under both policies, so nothing is
// aligned further than asked. A fresh chunk is sure to hold a request with its worst-case
// padding (align - 16), which is what the shared-chunk threshold counts.
// allocate<Size, Align>() rounds at compile time.
//
// Counted chunks (`local` only, for the default pool's per-CPU state, decisions 0113 and
// 0235): every shared chunk's header counts the blocks carved from it and the blocks out,
// plus one while the chunk is current, so the current chunk never reads empty. The count out
// is in two parts. `live` is what the owner lowers and raises as blocks go to and come back
// from its free lists (count_freed, count_taken); `rest` holds what is above count_step when
// blocks are carved. When `live` reaches 0 the owner calls recount, which moves up to
// count_step from `rest`: so the owner gets a call about every count_step blocks that a
// chunk gets back, not only when it is empty. `live` is 0 only when `rest` is. A chunk that
// is empty is kept as the spare (keep) when there is no spare or the spare has a block out
// again; otherwise the owner takes its blocks off its free lists and it goes back to the
// source (give_back). A lone chunk is never counted or given back. `Extra` is the owner's
// own record in each chunk's header.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/provider.hpp>

// Not `detail`: pool.hpp's detail is in an inline namespace, and a second one here would
// make vtr::alloc::detail ambiguous.
namespace vtr::alloc::pool_detail {

// How a chunk_carver sizes and labels its chunks.
struct chunk_carver_options {
  std::size_t chunk_bytes = 64 * 1024;
  // Chunks aligned to chunk_bytes (a power of two), so chunk_owner(p) finds the chunk of
  // any pointer the carver gave out from a regular chunk (the source is asked for that
  // alignment).
  bool aligned_chunks = false;
  // Recorded in every chunk's header, for chunk_owner (the per-CPU state, for the pool).
  const void* owner = nullptr;
};

// Nothing of the owner's in the chunks' headers.
struct no_extra {};

// The chunk carver (see the top of this file).
template <allocation_source Source = pages, sync_policy Sync = concurrent, class Extra = no_extra>
class chunk_carver {
  struct chunk {
    chunk* next;
    chunk* prev;       // `local` only: the chunk before it on the list, or nullptr
    std::size_t size;  // bytes, header included (what the source was asked for)
    std::size_t align; // the alignment the source was asked for
    const void* owner;
    typename Sync::template atomic<std::size_t> used; // payload bytes handed out, padding included
    // Counted chunks only (`local`; the top of this file): blocks carved from the chunk, and
    // the blocks out (not on the owner's free lists) plus one while the chunk is current,
    // in two parts.
    std::size_t carved;
    std::size_t live;
    std::size_t rest;
    [[no_unique_address]] Extra extra;
  };
  static constexpr std::size_t header = align_up(sizeof(chunk), alignment);

public:
  static constexpr bool deallocate_is_noop = true;
  static constexpr std::size_t header_bytes = header; // at the start of every chunk
  // Counted chunks: how many blocks a chunk gets back between two calls of recount.
  static constexpr std::size_t count_step = 128;

  explicit chunk_carver(Source source = {}, chunk_carver_options options = {}) noexcept
      : source_(source), chunk_bytes_(options.chunk_bytes), owner_(options.owner),
        aligned_(options.aligned_chunks) {
    VTR_ASSERT(chunk_bytes_ >= 4 * header && (!aligned_ || is_pow2(chunk_bytes_)));
  }
  chunk_carver(const chunk_carver&) = delete;
  chunk_carver& operator=(const chunk_carver&) = delete;
  ~chunk_carver() { release(); }

  // `bytes` (rounded up to 16) aligned to `align` (a power of two, at least 16, or
  // `natural`: allocator.hpp), or nullptr when the source is out of memory.
  void* allocate(std::size_t bytes, std::size_t align = natural) noexcept {
    if (!valid_alignment(align) || bytes > SIZE_MAX / 4 || align > SIZE_MAX / 4)
      return nullptr;
    return allocate_rounded(bytes == 0 ? alignment : align_up(bytes, alignment),
                            resolve_alignment(bytes, align));
  }
  // The same with the rounding done at compile time.
  template <std::size_t Size, std::size_t Align = natural>
  void* allocate() noexcept {
    static_assert(valid_alignment(Align) && Size <= SIZE_MAX / 4 && Align <= SIZE_MAX / 4);
    constexpr std::size_t n = Size == 0 ? alignment : align_up(Size, alignment);
    return allocate_rounded(n, resolve_alignment(Size, Align));
  }

  void deallocate(void*, std::size_t, std::size_t = natural) noexcept {}
  template <std::size_t Size, std::size_t Align = natural>
  void deallocate(void*) noexcept {}

  // `n` bytes aligned to `align`, both already rounded: n a multiple of 16, align a power of
  // two of at least 16 (a bucket's size and alignment, for the pool). The current chunk's
  // bump inline; a new chunk, the spare or a lone chunk out of line (allocate_more), so the
  // bump saves no registers.
  VTR_ALLOC_FORCE_INLINE void* allocate_rounded(std::size_t n, std::size_t align) noexcept {
    if (n + (align - alignment) <= payload() / 2) [[likely]]
      if (chunk* c = current_.load(std::memory_order_acquire)) [[likely]]
        if (void* p = take(c, n, align)) [[likely]]
          return p;
    return allocate_more(n, align);
  }

private:
  // allocate_rounded's slow path: the request alone, or the current chunk is full or absent.
  [[gnu::noinline]] void* allocate_more(std::size_t n, std::size_t align) noexcept {
    // The threshold counts the worst-case prepadding, so a fresh chunk always holds the
    // request.
    if (n + (align - alignment) > payload() / 2)
      return allocate_alone(n, align);
    chunk* c = current_.load(std::memory_order_acquire);
    for (;;) {
      if (c)
        if (void* p = take(c, n, align))
          return p;
      // Full, or no chunk yet: install the spare, or a new chunk.
      void* block = nullptr;
      chunk* fresh = spare_.exchange(nullptr, std::memory_order_acquire);
      if (fresh) {
        block = take(fresh, n, align);
        if (!block) {
          retired_.fetch_add(1, std::memory_order_relaxed);
          fresh = nullptr;
        }
      }
      if (!fresh) {
        fresh = new_chunk(chunk_bytes_, aligned_ ? chunk_bytes_ : alignment);
        if (!fresh)
          return nullptr;
        block = take(fresh, n, align); // fits: with its padding, at most half the payload
      }
      if (current_.compare_exchange_strong(c, fresh, std::memory_order_acq_rel,
                                           std::memory_order_acquire)) {
        if constexpr (!Sync::is_concurrent) {
          count_out(*fresh); // current
          if (c) {
            if (c->rest)
              --c->rest;
            else
              --c->live;
          }
        }
        return block;
      }
      // Another thread installed a chunk first: offer ours as the next spare.
      chunk* expected = nullptr;
      if (!spare_.compare_exchange_strong(expected, fresh, std::memory_order_release,
                                          std::memory_order_relaxed))
        retired_.fetch_add(1, std::memory_order_relaxed);
      return block;
    }
  }

public:
  // Chunks held now (taken from the source, not given back by recycle), the bytes they
  // hold, and how many were retired with their tails unused.
  [[nodiscard]] std::size_t chunks() const noexcept {
    return chunks_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::size_t reserved_bytes() const noexcept {
    return reserved_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::size_t retired() const noexcept {
    return retired_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::size_t chunk_bytes() const noexcept { return chunk_bytes_; }
  // The largest request served from a shared chunk; larger ones get a chunk of their own.
  [[nodiscard]] std::size_t max_shared() const noexcept { return payload() / 2; }

  // The owner recorded in the chunk holding `block`, for a carver with aligned chunks of
  // `chunk_bytes` and a pointer it gave out from a shared (not a lone) chunk.
  static const void* chunk_owner(const void* block, std::size_t chunk_bytes) noexcept {
    const auto a = reinterpret_cast<std::uintptr_t>(block) & ~(std::uintptr_t{chunk_bytes} - 1);
    return reinterpret_cast<const chunk*>(a)->owner;
  }

  // Counted chunks (the top of this file), for the default pool's owner of the chunks only:
  // `block` is one it gave out from a shared chunk of a carver with aligned chunks of
  // `ChunkBytes`. count_taken: a block of the chunk came off a free list. count_freed: one
  // went onto a free list; true when recount is due. recount: true when the chunk is empty
  // (call keep, then give_back). count_taken_again: count_taken for a block that was put
  // aside (in `Extra`) and not on a free list, so that `live` does not grow past count_step
  // and the frees to come are noticed in time.
  template <std::size_t ChunkBytes>
  static void count_taken(const void* block) noexcept {
    ++chunk_at<ChunkBytes>(block)->live;
  }
  template <std::size_t ChunkBytes>
  static bool count_freed(const void* block) noexcept {
    return --chunk_at<ChunkBytes>(block)->live == 0;
  }
  template <std::size_t ChunkBytes>
  static bool recount(const void* block) noexcept {
    chunk* c = chunk_at<ChunkBytes>(block);
    c->live = c->rest < count_step ? c->rest : count_step;
    c->rest -= c->live;
    return c->live == 0;
  }
  template <std::size_t ChunkBytes>
  static void count_taken_again(const void* block) noexcept {
    count_out(*chunk_at<ChunkBytes>(block));
  }
  // The blocks out, plus one while the chunk is current.
  template <std::size_t ChunkBytes>
  static std::size_t live_blocks(const void* block) noexcept {
    const chunk* c = chunk_at<ChunkBytes>(block);
    return c->live + c->rest;
  }
  // The owner's record in the chunk.
  template <std::size_t ChunkBytes>
  static Extra& extra(const void* block) noexcept {
    return chunk_at<ChunkBytes>(block)->extra;
  }
  template <std::size_t ChunkBytes>
  static std::size_t carved_blocks(const void* block) noexcept {
    return chunk_at<ChunkBytes>(block)->carved;
  }
  // The start of the chunk the bump carves from now, or nullptr before the first.
  [[nodiscard]] const void* current_chunk() const noexcept {
    return current_.load(std::memory_order_relaxed);
  }
  // A counted chunk that is empty (`live` 0: not current): kept as the spare, its blocks left
  // on the owner's free lists, when it is the spare already, there is none, or the spare has
  // a block out again (then it is the spare in its place). False when the spare is held and
  // empty: then the caller takes this chunk's blocks off its free lists and gives it back.
  template <std::size_t ChunkBytes>
  bool keep(const void* block) noexcept {
    static_assert(!Sync::is_concurrent, "counted chunks are the owner's: local only");
    chunk* c = chunk_at<ChunkBytes>(block);
    VTR_ASSERT(c->live == 0);
    if (kept_ && kept_ != c && kept_->live == 0)
      return false;
    kept_ = c;
    return true;
  }
  // An empty counted chunk that keep did not keep, its blocks off the owner's free lists (the
  // owner holds no pointer into it): back to the source.
  template <std::size_t ChunkBytes>
  void give_back(const void* block) noexcept {
    static_assert(!Sync::is_concurrent, "counted chunks are the owner's: local only");
    chunk* c = chunk_at<ChunkBytes>(block);
    VTR_ASSERT(c->live == 0 && c != kept_);
    if (c->next)
      c->next->prev = c->prev;
    if (c->prev)
      c->prev->next = c->next;
    else
      list_.store(c->next, std::memory_order_relaxed);
    const std::size_t size = c->size, align = c->align;
    chunks_.fetch_sub(1, std::memory_order_relaxed);
    reserved_.fetch_sub(size, std::memory_order_relaxed);
    given_back_.fetch_add(1, std::memory_order_relaxed);
    c->~chunk();
    source_.deallocate(c, size, align);
  }
  // Chunks given back by give_back.
  [[nodiscard]] std::size_t given_back() const noexcept {
    return given_back_.load(std::memory_order_relaxed);
  }

private:
  template <std::size_t ChunkBytes>
  static chunk* chunk_at(const void* block) noexcept {
    static_assert(is_pow2(ChunkBytes));
    const auto a = reinterpret_cast<std::uintptr_t>(block) & ~(std::uintptr_t{ChunkBytes} - 1);
    return reinterpret_cast<chunk*>(a);
  }
  static void count_out(chunk& c) noexcept {
    if (c.live < count_step) [[unlikely]]
      ++c.live;
    else
      ++c.rest;
  }
  [[nodiscard]] std::size_t payload() const noexcept { return chunk_bytes_ - header; }
  static std::byte* data(chunk* c) noexcept { return reinterpret_cast<std::byte*>(c) + header; }

  // n bytes aligned to `align` from chunk c, or nullptr when it is full. The bump pointer
  // need not be aligned: the block starts after exactly the padding its address needs
  // (prepadding), so nothing is aligned beyond what the request asks. Concurrent, the new
  // offset is claimed by compare-and-swap (a thread that lost recomputes the padding from
  // the offset it now sees); local, by a plain store.
  void* take(chunk* c, std::size_t n, std::size_t align) noexcept {
    const auto at = reinterpret_cast<std::uintptr_t>(data(c));
    std::size_t off = c->used.load(std::memory_order_relaxed);
    for (;;) {
      const std::size_t start = align_up(at + off, align) - at;
      if (start > payload() || n > payload() - start)
        return nullptr;
      if constexpr (Sync::is_concurrent) {
        if (c->used.compare_exchange_weak(off, start + n, std::memory_order_relaxed,
                                          std::memory_order_relaxed))
          return data(c) + start;
      } else {
        c->used.store(start + n, std::memory_order_relaxed);
        ++c->carved;
        count_out(*c);
        return data(c) + start;
      }
    }
  }
  static void* align_block(std::byte* p, std::size_t align) noexcept {
    const auto a = reinterpret_cast<std::uintptr_t>(p);
    return p + (align_up(a, align) - a);
  }

  // A chunk of `bytes` aligned to `align` (the chunk size for shared chunks of an aligned
  // carver; 16 otherwise, lone chunks included: their block's padding is in `bytes`).
  chunk* new_chunk(std::size_t bytes, std::size_t align) noexcept {
    void* m = source_.allocate(bytes, align);
    if (!m)
      return nullptr;
    auto* c = ::new (m) chunk{nullptr, nullptr, bytes, align, owner_, {}, 0, 0, 0, {}};
    c->used.store(0, std::memory_order_relaxed);
    c->next = list_.load(std::memory_order_relaxed);
    while (!list_.compare_exchange_weak(c->next, c, std::memory_order_release,
                                        std::memory_order_relaxed)) {
    }
    if constexpr (!Sync::is_concurrent)
      if (c->next)
        c->next->prev = c;
    chunks_.fetch_add(1, std::memory_order_relaxed);
    reserved_.fetch_add(bytes, std::memory_order_relaxed);
    return c;
  }

  void* allocate_alone(std::size_t n, std::size_t align) noexcept {
    const std::size_t need = n + (align - alignment); // n and align are under SIZE_MAX / 4
    chunk* c = new_chunk(header + need, alignment);
    if (!c)
      return nullptr;
    c->used.store(need, std::memory_order_relaxed);
    return align_block(data(c), align);
  }

  void release() noexcept {
    if constexpr (allocator<Source> && !vtr::alloc::deallocate_is_noop<Source>) {
      chunk* c = list_.exchange(nullptr, std::memory_order_acquire);
      while (c) {
        chunk* next = c->next;
        const std::size_t size = c->size, align = c->align;
        c->~chunk();
        source_.deallocate(c, size, align);
        c = next;
      }
    }
  }

  [[no_unique_address]] Source source_;
  std::size_t chunk_bytes_;
  const void* owner_;
  bool aligned_;
  typename Sync::template atomic<chunk*> current_{nullptr};
  typename Sync::template atomic<chunk*> spare_{nullptr};
  typename Sync::template atomic<chunk*> list_{nullptr};
  typename Sync::template atomic<std::size_t> chunks_{0};
  typename Sync::template atomic<std::size_t> reserved_{0};
  typename Sync::template atomic<std::size_t> retired_{0};
  typename Sync::template atomic<std::size_t> given_back_{0}; // by give_back
  chunk* kept_ = nullptr; // counted chunks: the spare (keep), or nullptr
};

} // namespace vtr::alloc::pool_detail
