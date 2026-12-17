// Arenas: allocation is a pointer increment, freeing is wholesale.
//
// span_arena: one region given by the caller, with mark and rewind. Single owner.
//
// arena_operations: typed allocation (make, make_array, copy) for every arena handle
// (decision 0100 item 4). An arena runs no destructor, so it makes only trivially
// destructible types: rewinding or releasing it then skips nothing.
//
// arena_allocator, arena_ref, arena_source, owned_arena, block_arenas: arenas lent per
// request or response, for libraries that let their caller choose the memory
// (arena_ref.hpp, included at the end).
//
// chunk_bump<Source, Sync> (decision 0040): chunks taken from `Source` (tracked pages by
// default) and handed out by a bump pointer; deallocate does nothing, and the destructor
// returns every chunk to the source (nothing, when the source cannot deallocate). Not a
// singleton: a request or connection can own one for locality. Thread-safe with
// `concurrent` (the default), lock-free; `local` gives the same arena for one owner with
// no atomic instructions (the per-CPU arena).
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
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/provider.hpp>

namespace vtr::alloc {

// Typed allocation over an arena handle's allocate(n, align), as a base of each handle
// (span_arena, arena_ref, owned_arena, arena_handle). Each gives nullptr, an empty span or
// std::nullopt when the arena is full, never a throw: a full arena is the caller's sizing,
// answered as a value (a server's 500). What is made lives as long as the arena, or until a
// rewind to a mark taken before it.
struct arena_operations {
  // A T constructed from `args` in the arena, or nullptr when it is full. T must be
  // trivially destructible (a compile error otherwise): the arena runs no destructor. A
  // constructor that throws leaves its bytes in the arena.
  template <class T, class Self, class... Args>
  [[nodiscard]] T* make(this Self&& self,
                        Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
    static_assert(std::is_trivially_destructible_v<T>,
                  "an arena runs no destructor: make<T> takes trivially destructible types "
                  "(decision 0100 item 4)");
    void* p = self.allocate(sizeof(T), alignof(T));
    return p == nullptr ? nullptr : ::new (p) T(std::forward<Args>(args)...);
  }
  // `count` value-initialized T in the arena; an empty span with a null data() when it is
  // full or the size overflows. The same rule on T as make().
  template <class T, class Self>
  [[nodiscard]] std::span<T>
  make_array(this Self&& self,
             std::size_t count) noexcept(std::is_nothrow_default_constructible_v<T>) {
    static_assert(std::is_trivially_destructible_v<T>,
                  "an arena runs no destructor: make_array<T> takes trivially destructible "
                  "types (decision 0100 item 4)");
    if (count > max_request / sizeof(T))
      return {};
    void* p = self.allocate(count * sizeof(T), alignof(T));
    if (p == nullptr)
      return {};
    T* first = static_cast<T*>(p);
    for (std::size_t i = 0; i < count; ++i)
      ::new (first + i) T();
    return {first, count};
  }
  // A copy of `text` in the arena, or std::nullopt when it is full. Empty text takes no
  // room.
  template <class Self>
  [[nodiscard]] std::optional<std::string_view> copy(this Self&& self,
                                                     std::string_view text) noexcept {
    if (text.empty())
      return std::string_view{};
    auto* p = static_cast<char*>(self.allocate(text.size(), 1));
    if (p == nullptr)
      return std::nullopt;
    std::memcpy(p, text.data(), text.size());
    return std::string_view(p, text.size());
  }
};

class span_arena : public arena_operations {
public:
  explicit span_arena(std::span<std::byte> region) noexcept : region_(region) {}

  [[nodiscard]] void* allocate(std::size_t n,
                               std::size_t align = alignof(std::max_align_t)) noexcept {
    VTR_ASSERT(is_pow2(align));
    auto base = reinterpret_cast<std::uintptr_t>(region_.data());
    std::size_t start = align_up(base + used_, align) - base;
    if (start > region_.size() || n > region_.size() - start)
      return nullptr;
    used_ = start + n;
    if (used_ > high_water_)
      high_water_ = used_;
    return region_.data() + start;
  }

  struct mark_t {
    std::size_t used;
  };
  [[nodiscard]] mark_t mark() const noexcept { return {used_}; }
  void rewind(mark_t m) noexcept {
    VTR_ASSERT(m.used <= used_);
    used_ = m.used;
  }
  void reset() noexcept { used_ = 0; }

  [[nodiscard]] std::size_t used() const noexcept { return used_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return region_.size(); }
  [[nodiscard]] std::size_t high_water() const noexcept { return high_water_; }

private:
  std::span<std::byte> region_;
  std::size_t used_ = 0;
  std::size_t high_water_ = 0;
};

// How a chunk_bump sizes and labels its chunks.
struct chunk_bump_options {
  std::size_t chunk_bytes = 64 * 1024;
  // Chunks aligned to chunk_bytes (a power of two), so chunk_owner(p) finds the chunk of
  // any pointer the arena gave out from a regular chunk (the source is asked for that
  // alignment).
  bool aligned_chunks = false;
  // Recorded in every chunk's header, for chunk_owner (the per-CPU state, for the pool).
  const void* owner = nullptr;
};

// The family's chunk carver (the header comment): what default_pool's per-CPU chunks
// come from.
template <allocation_source Source = pages, sync_policy Sync = concurrent>
class chunk_bump {
  struct chunk {
    chunk* next;
    std::size_t size;  // bytes, header included (what the source was asked for)
    std::size_t align; // the alignment the source was asked for
    const void* owner;
    typename Sync::template atomic<std::size_t> used; // payload bytes handed out, padding included
  };
  static constexpr std::size_t header = align_up(sizeof(chunk), alignment);

public:
  static constexpr bool deallocate_is_noop = true;
  static constexpr std::size_t header_bytes = header; // at the start of every chunk

  explicit chunk_bump(Source source = {}, chunk_bump_options o = {}) noexcept
      : source_(source), chunk_bytes_(o.chunk_bytes), owner_(o.owner), aligned_(o.aligned_chunks) {
    VTR_ASSERT(chunk_bytes_ >= 4 * header && (!aligned_ || is_pow2(chunk_bytes_)));
  }
  chunk_bump(const chunk_bump&) = delete;
  chunk_bump& operator=(const chunk_bump&) = delete;
  ~chunk_bump() { release(); }

  // `n` bytes (rounded up to 16) aligned to `align` (a power of two, at least 16, or
  // `natural`: allocator.hpp), or nullptr when the source is out of memory.
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    if (!valid_alignment(align) || n > SIZE_MAX / 4 || align > SIZE_MAX / 4)
      return nullptr;
    return allocate_rounded(n == 0 ? alignment : align_up(n, alignment),
                            resolve_alignment(n, align));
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

private:
  // n a multiple of 16, align a power of two of at least 16.
  void* allocate_rounded(std::size_t n, std::size_t align) noexcept {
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
      void* p = nullptr;
      chunk* fresh = spare_.exchange(nullptr, std::memory_order_acquire);
      if (fresh) {
        p = take(fresh, n, align);
        if (!p) {
          retired_.fetch_add(1, std::memory_order_relaxed);
          fresh = nullptr;
        }
      }
      if (!fresh) {
        fresh = new_chunk(chunk_bytes_, aligned_ ? chunk_bytes_ : alignment);
        if (!fresh)
          return nullptr;
        p = take(fresh, n, align); // fits: with its padding, at most half the payload
      }
      if (current_.compare_exchange_strong(c, fresh, std::memory_order_acq_rel,
                                           std::memory_order_acquire))
        return p;
      // Another thread installed a chunk first: offer ours as the next spare.
      chunk* expected = nullptr;
      if (!spare_.compare_exchange_strong(expected, fresh, std::memory_order_release,
                                          std::memory_order_relaxed))
        retired_.fetch_add(1, std::memory_order_relaxed);
      return p;
    }
  }

public:
  // Chunks taken from the source so far (all held until the destructor), the bytes they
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

  // The owner recorded in the chunk holding `p`, for an arena with aligned chunks of
  // `chunk_bytes` and a pointer it gave out from a shared (not a lone) chunk.
  static const void* chunk_owner(const void* p, std::size_t chunk_bytes) noexcept {
    const auto a = reinterpret_cast<std::uintptr_t>(p) & ~(std::uintptr_t{chunk_bytes} - 1);
    return reinterpret_cast<const chunk*>(a)->owner;
  }

private:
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
        return data(c) + start;
      }
    }
  }
  static void* align_block(std::byte* p, std::size_t align) noexcept {
    const auto a = reinterpret_cast<std::uintptr_t>(p);
    return p + (align_up(a, align) - a);
  }

  // A chunk of `bytes` aligned to `align` (the chunk size for shared chunks of an aligned
  // arena; 16 otherwise, lone chunks included: their block's padding is in `bytes`).
  chunk* new_chunk(std::size_t bytes, std::size_t align) noexcept {
    void* m = source_.allocate(bytes, align);
    if (!m)
      return nullptr;
    auto* c = ::new (m) chunk{nullptr, bytes, align, owner_, {}};
    c->used.store(0, std::memory_order_relaxed);
    c->next = list_.load(std::memory_order_relaxed);
    while (!list_.compare_exchange_weak(c->next, c, std::memory_order_release,
                                        std::memory_order_relaxed)) {
    }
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
};

} // namespace vtr::alloc

// The arenas lent per request or response (arena_ref, arena_source, owned_arena,
// block_arenas).
#include <vtr/allocators/arena_ref.hpp>
