// The one per-request arena (decision 0114): a concrete class, no template parameter and
// no type erasure, whose allocation inlines to a pointer bump and whose slow path (a new
// page from a buffer pool, or a run from the general-purpose heap) is in src/arena.cpp.
//
// Memory: an arena draws from an arena_memory (made by the composition, one per core,
// outliving its arenas). A request that fits a page's room takes a page from
// `arena_memory::pages` (no pool: a heap run of `page_bytes`); a larger one, or one the pool
// refuses, takes a run of its own from the heap (`take`, default_pool by default). The arena
// has no ceiling: a refusal means the memory is short, and is a value (nullptr, counted in
// arena_stats::refusals): exhaustion the caller can wait out (decision 0096 item 4).
//
// Ownership: single owner, one core; neither copied nor moved. release() (and the
// destructor) gives every block back. Pointers the arena handed out stay valid until a
// release, a rewind to a position taken before them, or the end of the arena that adopted
// them. The arena runs no destructor: make<T> and make_array<T> take trivially destructible
// types only.
//
// Positions: mark() records where the arena is; rewind(position) gives back every block
// taken after it and drops what the current page handed out after it. A position is valid
// until a rewind to an earlier one, release(), reset() or adopt(); rewinding to one the
// arena has already gone back past is a contract violation (asserted where it can be seen).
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
#include <vtr/core/panic.hpp>

namespace vtr {
class buffer_pool;
} // namespace vtr

namespace vtr::alloc {

// What the arenas over one arena_memory did. Written only by the slow path, rewind and
// release, never by the inline bump; a test may reset it between requests.
struct arena_stats {
  std::size_t pages_taken = 0; // page-sized blocks taken (from the pool, or the heap)
  std::size_t pages_given = 0; // page-sized blocks given back
  std::size_t runs_taken = 0;  // blocks of one request's size taken from the heap
  std::size_t runs_given = 0;  // runs given back
  std::size_t refusals = 0;    // allocations refused: the pool and the heap both said no
  std::size_t peak_used = 0;   // the largest used() an arena had, seen at rewind or release
  std::size_t peak_held = 0;   // the largest held() an arena had, seen when it took a block
  std::size_t arenas = 0;      // releases that gave back at least one block
};

// The heap an arena_memory uses unless set: default_pool (allocators' pool.hpp).
void* default_take(void* ctx, std::size_t bytes, std::size_t align) noexcept;
void default_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept;

// What arenas draw from (see the top of this file): pages from a buffer pool, else from the
// heap, and runs from the heap. One concrete struct, made by the composition and outliving
// every arena over it; the arenas write `stats`. The two function pointers are called only
// on the slow path, once per block.
struct arena_memory {
  vtr::buffer_pool* pages = nullptr; // pages; null: pages of page_bytes from the heap
  std::size_t page_bytes = 4096;     // with no pool (0: no page; every request is a run)
  // The general-purpose heap: blocks of `bytes` aligned to `align` (nullptr when it
  // refuses), and their return with the same size and alignment.
  void* (*take)(void* ctx, std::size_t bytes, std::size_t align) noexcept = default_take;
  void (*give)(void* ctx, void* p, std::size_t bytes, std::size_t align) noexcept = default_give;
  void* ctx = nullptr; // passed to take and give
  arena_stats stats{};
};

// The per-request arena (see the top of this file).
class arena {
  struct block;

public:
  // The alignment every block's room starts and ends on; the inline path serves constant
  // alignments up to it.
  static constexpr std::size_t fast_align = 16;

  // An empty arena over `memory`, which must outlive it.
  explicit arena(arena_memory& memory) noexcept : memory_(&memory) {}
  // An arena whose first block is the caller's `room` (its first header_bytes, after
  // aligning its start to fast_align, hold the block's header), drawing from `more` when the
  // room is full (none: a refusal). The room must outlive the arena, is never given back and
  // is kept by release(). A room too small for its header and a byte is no room.
  explicit arena(std::span<std::byte> room, arena_memory* more = nullptr) noexcept;
  arena(const arena&) = delete;
  arena& operator=(const arena&) = delete;
  ~arena() { release(); }

  // `bytes` aligned to `align` (a power of two), or nullptr when the memory refuses. A
  // constant alignment of at most fast_align is the inline bump; any other alignment, and a
  // request the current page cannot hold, goes to the slow path. A zero-byte allocation
  // never fails and takes no room.
  [[nodiscard]] VTR_ALLOC_FORCE_INLINE void*
  allocate(std::size_t bytes, std::size_t align = alignof(std::max_align_t)) noexcept {
    if (!__builtin_constant_p(align) || align > fast_align)
      return allocate_slow(bytes, align); // a run-time alignment is checked there
    if (!is_pow2(align))                  // a constant: folds away, or always panics
      vtr::panic("arena: alignment is not a power of two");
    const auto c = reinterpret_cast<std::uintptr_t>(cur_);
    const std::uintptr_t at = (c + (align - 1)) & ~(align - 1);
    // end_ is aligned to fast_align and cur_ <= end_, so at <= end_: no wrap.
    if (bytes > reinterpret_cast<std::uintptr_t>(end_) - at) [[unlikely]]
      return allocate_slow(bytes, align);
    cur_ = reinterpret_cast<std::byte*>(at + bytes);
    return reinterpret_cast<void*>(at);
  }

  // Typed allocation, mirrored in `libraries/core/allocators/include/vtr/allocators/arena.hpp`
  // (arena_operations) until decision 0114 item 9.6 removes that one: change both.
  //
  // A T constructed from `args`, or nullptr when the memory refuses. A constructor that
  // throws leaves its bytes in the arena.
  template <class T, class... Args>
  [[nodiscard]] T* make(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
    static_assert(std::is_trivially_destructible_v<T>,
                  "an arena runs no destructor: make<T> takes trivially destructible types");
    void* p = allocate(sizeof(T), alignof(T));
    return p == nullptr ? nullptr : ::new (p) T(std::forward<Args>(args)...);
  }
  // `count` value-initialized T; an empty span with a null data() when the memory refuses
  // or the size overflows.
  template <class T>
  [[nodiscard]] std::span<T>
  make_array(std::size_t count) noexcept(std::is_nothrow_default_constructible_v<T>) {
    static_assert(std::is_trivially_destructible_v<T>,
                  "an arena runs no destructor: make_array<T> takes trivially destructible "
                  "types");
    if (count > max_request / sizeof(T))
      return {};
    void* p = allocate(count * sizeof(T), alignof(T));
    if (p == nullptr)
      return {};
    T* first = static_cast<T*>(p);
    for (std::size_t i = 0; i < count; ++i)
      ::new (first + i) T();
    return {first, count};
  }
  // A copy of `text`, or std::nullopt when the memory refuses. Empty text takes no room.
  [[nodiscard]] std::optional<std::string_view> copy(std::string_view text) noexcept {
    if (text.empty())
      return std::string_view{};
    auto* p = static_cast<char*>(allocate(text.size(), 1));
    if (p == nullptr)
      return std::nullopt;
    std::memcpy(p, text.data(), text.size());
    return std::string_view(p, text.size());
  }

  // Grows the allocation at `last` from `old_bytes` to `new_bytes` in place, when it is the
  // newest allocation of the current page and the page has the room; false (nothing
  // changed) otherwise, or when new_bytes is smaller (see shrink).
  [[nodiscard]] bool extend(void* last, std::size_t old_bytes, std::size_t new_bytes) noexcept {
    // A smaller new_bytes wraps the difference past any page's room: false.
    if (static_cast<std::byte*>(last) + old_bytes != cur_ ||
        new_bytes - old_bytes > static_cast<std::size_t>(end_ - cur_))
      return false;
    cur_ += new_bytes - old_bytes;
    return true;
  }
  // Gives back the tail of the allocation at `last` past `new_bytes` (of `old_bytes`), when
  // it is the newest allocation of the current page; false (nothing changed: the tail stays
  // taken until the arena is released) otherwise, or when new_bytes is larger.
  bool shrink(void* last, std::size_t old_bytes, std::size_t new_bytes) noexcept {
    if (static_cast<std::byte*>(last) + old_bytes != cur_ || new_bytes > old_bytes)
      return false;
    const std::size_t now = used();
    peak_ = now > peak_ ? now : peak_;
    cur_ = static_cast<std::byte*>(last) + new_bytes;
    return true;
  }

  // Where the arena is, to rewind to (see the top of this file). A plain value.
  struct position {
    block* blocks;
    block* current;
    std::byte* cur;
    std::size_t retired;
  };
  [[nodiscard]] position mark() const noexcept { return {blocks_, current_, cur_, retired_}; }
  // Gives back every block taken after `to` and restores the current page's position.
  void rewind(position to) noexcept;

  // Gives every block back, newest first, except a caller's room, which it keeps (empty):
  // the arena is then as constructed. Touches no field of the arena after the first block
  // goes back, so the arena may live in one of its own blocks.
  void release() noexcept;
  void reset() noexcept { release(); }

  // Takes `from`'s blocks and position whole and leaves `from` empty; no byte moves, so
  // pointers into the blocks stay valid. This arena must hold no block (a caller's room is
  // one) and draw from the same memory (both asserted). A room `from` holds comes along and
  // must outlive this arena.
  void adopt(arena& from) noexcept;

  // Bytes handed out (alignment padding included, headers not), now.
  [[nodiscard]] std::size_t used() const noexcept {
    return current_ == nullptr
               ? retired_
               : retired_ + static_cast<std::size_t>(
                                cur_ - (reinterpret_cast<std::byte*>(current_) + header_bytes));
  }
  // Bytes of the blocks held, headers and a caller's room included.
  [[nodiscard]] std::size_t held() const noexcept;
  // The largest used() the arena has had since it was made.
  [[nodiscard]] std::size_t peak() const noexcept {
    const std::size_t now = used();
    return now > peak_ ? now : peak_;
  }
  [[nodiscard]] arena_memory* memory() const noexcept { return memory_; }

private:
  // At the start of every block, rounded up to fast_align (src/arena.cpp says what each
  // field holds).
  struct block {
    block* next;
    void (*release)(void* ctx, std::byte* storage) noexcept;
    void* ctx;
    std::size_t bytes;
    std::size_t held;
  };

public:
  // The header at the start of every block: what a caller's room needs besides its bytes.
  static constexpr std::size_t header_bytes =
      (sizeof(block) + fast_align - 1) / fast_align * fast_align;

private:
  // src/arena.cpp: a request the inline path does not serve, and the block it may need.
  void* allocate_slow(std::size_t n, std::size_t align) noexcept;
  block* take_block(arena_memory& memory, std::size_t n, std::size_t align) noexcept;

  // Where an empty arena's cur_ and end_ point: a zero-byte allocation returns it, any
  // other reaches the slow path.
  alignas(fast_align) static std::byte empty_[fast_align];

  std::byte* cur_ = empty_;  // the next free byte of the current page
  std::byte* end_ = empty_;  // the end of its room, aligned to fast_align
  block* current_ = nullptr; // the current page's header; nullptr before the first
  block* blocks_ = nullptr;  // every block held, pages and runs, newest first
  std::size_t retired_ = 0;  // bytes handed out from blocks that are not current
  std::size_t peak_ = 0;     // the largest used() seen at a rewind, shrink or release
  arena_memory* memory_;     // what the slow path draws from; null: a room alone
};

} // namespace vtr::alloc
