// An arena that says, where it is made, what it draws from: a buffer pool and then a heap, a
// buffer pool and nothing else, or a heap (decision 0251).
//
//   auto notes = alloc::arena_from(buffers, alloc::then_heap);
//
// arena_from makes a standalone_arena: an alloc::arena with a page_supply of its own beside
// it. pages_from makes a page_supply from the same arguments, for a program that makes many
// arenas over one, which keeps a spare heap page between them and counts what they did.
//
// The pool or the heap must outlive the arena, or the supply and every arena over it. A heap
// is anything that models alloc::allocator. One without state (default_pool, gheap's
// general_heap) is known by its type, so it may be a temporary; one with state is kept by
// reference, and a temporary does not compile.
//
// A pool lends whole buffers, each a page, of which arena::header_bytes are the arena's: a
// pool whose buffers have no 16 bytes besides is a contract violation. What the pool cannot
// give comes from the heap named after it: a piece larger than a page's room in a block of
// its own size, and a page, when the pool has none, in a block of the same size as a buffer.
// Each block goes back to where it came from. After `only` it comes from nowhere, and the
// program ends, as it does when a heap has no memory (decision 0295): for work whose size is
// known, not for what a stranger sends. An allocator that says no at a limit
// (alloc::limited) is no heap for an arena, which has nobody to say it to: it does not
// compile.
//
// Two standalone arenas have two supplies, so neither can adopt() the other, and only a
// Debug build tells the marks of all their arenas apart (arena.hpp, "Positions").
#pragma once

#include <cstddef>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::alloc {

// The heap that arenas use unless they are told another: default_pool.
inline constexpr default_pool default_heap{};

// After a pool: nothing else. A piece that no buffer holds, and one more page than a pool of a
// fixed size has, end the program.
struct only_t {};
inline constexpr only_t only{};
// After a pool: default_heap, which lasts as long as the machine has memory.
struct then_heap_t {};
inline constexpr then_heap_t then_heap{};

// A heap that an arena can draw from: one that never says no.
template <class H>
concept arena_heap = allocator<H> && !can_refuse<H>;

namespace detail {
// A page_supply's hooks over a heap H: made anew when it has no state, else found by `ctx`.
template <class H>
void* supply_take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
  if constexpr (is_stateless<H>)
    return H{}.allocate(bytes, align);
  else
    return static_cast<H*>(ctx)->allocate(bytes, align);
}
template <class H>
void supply_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
  if constexpr (is_stateless<H>)
    H{}.deallocate(block, bytes, align);
  else
    static_cast<H*>(ctx)->deallocate(block, bytes, align);
}
// The hook of a supply that has nothing after its pool: the arena ends the program.
inline void* supply_nothing(void*, std::size_t, std::size_t) noexcept { return nullptr; }

// `pool`, whose buffers have room besides an arena's header (asserted). An arena uses a
// buffer in steps of fast_align.
inline vtr::buffer_pool* pages_of(vtr::buffer_pool& pool) noexcept {
  VTR_ASSERT(pool.buffer_size() >= arena::header_bytes + arena::fast_align);
  return &pool;
}
} // namespace detail

// A supply of `pool`'s buffers and nothing else.
[[nodiscard]] inline page_supply pages_from(vtr::buffer_pool& pool, only_t) noexcept {
  return {.pages = detail::pages_of(pool), .take = detail::supply_nothing};
}
// A supply of `pool`'s buffers, and of default_heap where they do not do.
[[nodiscard]] inline page_supply pages_from(vtr::buffer_pool& pool, then_heap_t) noexcept {
  return {.pages = detail::pages_of(pool)};
}
// A supply of `pool`'s buffers, and of `heap` where they do not do.
template <arena_heap H>
  requires is_stateless<H>
[[nodiscard]] page_supply pages_from(vtr::buffer_pool& pool, H /*heap*/) noexcept {
  return {.pages = detail::pages_of(pool),
          .take = detail::supply_take<H>,
          .give = detail::supply_give<H>};
}
template <arena_heap H>
  requires(!is_stateless<H>)
[[nodiscard]] page_supply pages_from(vtr::buffer_pool& pool, H& heap) noexcept {
  return {.pages = detail::pages_of(pool),
          .take = detail::supply_take<H>,
          .give = detail::supply_give<H>,
          .ctx = &heap};
}
// A supply of pages of `bytes` each from `heap`, and of larger pieces from it.
template <arena_heap H>
  requires is_stateless<H>
[[nodiscard]] page_supply pages_from(H /*heap*/, std::size_t bytes = page_bytes) noexcept {
  return {.page_bytes = bytes, .take = detail::supply_take<H>, .give = detail::supply_give<H>};
}
template <arena_heap H>
  requires(!is_stateless<H>)
[[nodiscard]] page_supply pages_from(H& heap, std::size_t bytes = page_bytes) noexcept {
  return {.page_bytes = bytes,
          .take = detail::supply_take<H>,
          .give = detail::supply_give<H>,
          .ctx = &heap};
}

namespace detail {
// standalone_arena's first base, so that it is there before the arena and after it.
struct own_supply {
  page_supply supply;
};
} // namespace detail

// An alloc::arena with a page_supply of its own: for one job, where many arenas at a time
// share a supply. Neither copied nor moved.
class standalone_arena : private detail::own_supply, public arena {
public:
  // `from` is what pages_from takes.
  template <class... From>
    requires requires(From&&... from) { pages_from(static_cast<From &&>(from)...); }
  explicit standalone_arena(From&&... from) noexcept
      : own_supply{pages_from(static_cast<From&&>(from)...)}, arena(supply) {}
};

// An arena that draws from `from`, which is what pages_from takes.
template <class... From>
  requires requires(From&&... from) { pages_from(static_cast<From &&>(from)...); }
[[nodiscard]] standalone_arena arena_from(From&&... from) noexcept {
  return standalone_arena(static_cast<From&&>(from)...);
}

} // namespace vtr::alloc
