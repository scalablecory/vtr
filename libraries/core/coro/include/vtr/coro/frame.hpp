// Coroutine frame allocation policy (decisions 0013, 0040).
//
// A coroutine takes its frame from, in order:
//   - `std::allocator_arg, a` as its first two parameters (after the object, for a member
//     coroutine): `a` is any allocator of the family (vtr/allocators: an arena, singleton
//     or not, the default pool, a single-instance pool, pages, a fixed frame pool, an
//     adapter), its type a template argument:
//         template <class A> task<int> child(std::allocator_arg_t, A& a, int x);
//   - its object's coroutine_frame_allocator(), for a member coroutine of a
//     frame_allocator_owner: a reference to a stateful allocator, or a stateless one;
//   - otherwise alloc::default_pool, the thread-safe per-CPU bucketed pool.
// Allocators are passed by type, never erased (the family's only type erasure is the pmr
// adapter): a function that calls children passes its own `a` on, or a single-instance
// pool over it for a child called in a loop.
//
// operator delete learns only the frame's address and size, so the allocating overload,
// which knows the type, ends every frame in a trailer saying how to free it. Its first
// word, at the frame's size rounded up to a pointer:
//   0                    the default pool                            one word
//   1                    nothing to free: A's deallocate does nothing  one word
//                        (arenas, a single-instance pool): no call
//   &ops_for<A> | 1      A stateless                                 one word
//   &ops_for<A> | 3      A stateful: the object's address follows      two words
// detail::ops_for<A> is a constant per allocator type holding its deallocate function
// (aligned to a pointer, so &ops_for<A> | 1 is never 1).
// A frame is aligned naturally (alloc::natural: its size with the trailer rounded up to a
// power of two, from 16 to 64 bytes), since the size is all operator new is given: a frame
// under 64 bytes shares no cache line with another, a larger one starts on a line.
// Allocation failure is fatal (panic): frame storage is sized by the composition.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <tuple> // std::allocator_arg_t, which tuple's allocator constructors take
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/panic.hpp>

namespace vtr {

// What a frame can be allocated from: any allocator of the family.
template <class A>
concept frame_allocator_source = alloc::allocator<std::remove_cvref_t<A>>;

// A class whose member coroutines take their frames from the allocator it names, with no
// allocator argument on each: C++ passes the object to the promise's operator new as its
// first argument. A stateful allocator is returned by reference (it must outlive the
// frames); a stateless one may be returned by value. A [[no_unique_address]]
// alloc::held_allocator<A> member stores either, and is empty for a stateless A.
template <class T>
concept frame_allocator_owner = requires(T& t) {
  { t.coroutine_frame_allocator() } noexcept;
  requires frame_allocator_source<decltype(t.coroutine_frame_allocator())>;
  requires std::is_lvalue_reference_v<decltype(t.coroutine_frame_allocator())> ||
               alloc::is_stateless<std::remove_cvref_t<decltype(t.coroutine_frame_allocator())>>;
};

// The default pool as an lvalue, for an overload that passes "the default" on to a
// function taking `Frames&`. Empty and constant-initialized: no code, no state.
inline constinit alloc::default_pool default_frames{};

namespace detail {
// How to free a frame from an allocator of type A (see the trailer above).
struct frame_ops {
  void (*deallocate)(void* self, void* p, std::size_t size) noexcept;
};
template <class A>
inline constexpr bool frame_needs_self = !alloc::deallocate_is_noop<A> && !alloc::is_stateless<A>;
template <class A>
inline constexpr frame_ops ops_for = {
    [](void* self, void* p, std::size_t n) noexcept {
      if constexpr (alloc::is_stateless<A>)
        A{}.deallocate(p, n, alloc::natural);
      else
        static_cast<A*>(self)->deallocate(p, n, alloc::natural);
    },
};
inline constexpr std::uintptr_t frame_tag_default = 0;
inline constexpr std::uintptr_t frame_tag_nothing = 1;
} // namespace detail

// The trailer's unit: one pointer.
inline constexpr std::size_t frame_word = sizeof(void*);

// Where the trailer starts in a frame of n bytes: n rounded up to a frame_word.
inline std::size_t frame_offset(std::size_t n) noexcept {
  return (n + frame_word - 1) / frame_word * frame_word;
}

// A frame of n bytes plus its trailer, from `a`. Panics when out of memory.
template <frame_allocator_source A>
VTR_ALLOC_FORCE_INLINE inline void* frame_allocate(std::size_t n, A&& a) noexcept {
  using T = std::remove_cvref_t<A>;
  const std::size_t off = frame_offset(n);
  void* p;
  std::uintptr_t tag;
  if constexpr (std::same_as<T, alloc::default_pool>) {
    p = alloc::default_pool::allocate(off + frame_word);
    tag = detail::frame_tag_default;
  } else if constexpr (alloc::deallocate_is_noop<T>) {
    p = a.allocate(off + frame_word, alloc::natural);
    tag = detail::frame_tag_nothing;
  } else if constexpr (!detail::frame_needs_self<T>) {
    p = a.allocate(off + frame_word, alloc::natural);
    tag = reinterpret_cast<std::uintptr_t>(&detail::ops_for<T>) | 1;
  } else {
    static_assert(std::is_lvalue_reference_v<A>,
                  "a stateful allocator is referenced: pass an lvalue that outlives the frames");
    p = a.allocate(off + 2 * frame_word, alloc::natural);
    tag = reinterpret_cast<std::uintptr_t>(&detail::ops_for<T>) | 3;
  }
  if (!p)
    vtr::panic("coroutine frame allocation failed");
  auto* t = static_cast<std::byte*>(p) + off;
  std::memcpy(t, &tag, sizeof tag);
  if constexpr (!std::same_as<T, alloc::default_pool> && detail::frame_needs_self<T>) {
    const void* self = __builtin_addressof(a); // std::addressof without <memory>'s <ostream>
    std::memcpy(t + frame_word, &self, sizeof self);
  }
  return p;
}

// Always inlined (with frame_allocate): the frame's size is a constant in each
// coroutine's generated code, so the default pool's bucket is chosen at compile time.
// Frees a frame frame_allocate returned for n bytes, through the allocator its trailer
// names.
VTR_ALLOC_FORCE_INLINE inline void frame_deallocate(void* p, std::size_t n) noexcept {
  const std::size_t off = frame_offset(n);
  auto* t = static_cast<std::byte*>(p) + off;
  std::uintptr_t tag;
  std::memcpy(&tag, t, sizeof tag);
  if (tag == detail::frame_tag_default) {
    alloc::default_pool::deallocate(p, off + frame_word);
    return;
  }
  if (tag == detail::frame_tag_nothing)
    return;
  const auto* ops = reinterpret_cast<const detail::frame_ops*>(tag & ~std::uintptr_t{3});
  if (tag & 2) {
    void* self;
    std::memcpy(&self, t + frame_word, sizeof self);
    ops->deallocate(self, p, off + 2 * frame_word);
  } else {
    ops->deallocate(nullptr, p, off + frame_word);
  }
}

namespace detail {

template <class... Args>
inline constexpr bool leads_with_allocator_arg = false;
template <class First, class... Rest>
inline constexpr bool leads_with_allocator_arg<First, Rest...> =
    std::is_same_v<std::remove_cvref_t<First>, std::allocator_arg_t>;

// Mixin for promise types: the allocation order at the top of this header. The operators
// are always inlined into each coroutine, where the frame size is a constant.
struct frame_allocation {
  VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t n) {
    return frame_allocate(n, alloc::default_pool{});
  }
  template <class Self, class... Args>
    requires frame_allocator_owner<Self> && (!leads_with_allocator_arg<Args...>)
  VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t n, Self& self, Args&...) {
    return frame_allocate(n, self.coroutine_frame_allocator());
  }
  template <class A, class... Args>
    requires frame_allocator_source<A>
  VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t n, std::allocator_arg_t, A& a,
                                                   Args&...) {
    return frame_allocate(n, a);
  }
  template <class Self, class A, class... Args>
    requires frame_allocator_source<A>
  VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t n, Self&, std::allocator_arg_t, A& a,
                                                   Args&...) {
    return frame_allocate(n, a);
  }
  VTR_ALLOC_FORCE_INLINE static void operator delete(void* p, std::size_t n) noexcept {
    frame_deallocate(p, n);
  }
};

} // namespace detail

// Fixed-capacity frame storage, an allocator of the family: Count blocks of up to Size
// bytes each, no heap, every block aligned naturally for Size (natural alignment grows
// with size, so every frame that fits is aligned naturally too; blocks are spaced Size
// rounded up to that). A request that does not fit, or finds no block free, gets nullptr:
// as a coroutine's allocator that is the frame-allocation panic, so size it for the worst
// case.
template <std::size_t Size, std::size_t Count>
class fixed_frame_pool {
public:
  fixed_frame_pool() noexcept {
    for (std::size_t i = Count; i-- > 0;)
      push(block(i));
  }
  fixed_frame_pool(const fixed_frame_pool&) = delete;
  fixed_frame_pool& operator=(const fixed_frame_pool&) = delete;

  // A free block, or nullptr when n is over Size, the alignment is invalid or larger than
  // block_align, or every block is in use.
  void* allocate(std::size_t n, std::size_t align = alloc::natural) noexcept {
    if (n > Size || !alloc::valid_alignment(align) ||
        alloc::resolve_alignment(n, align) > block_align || !free_)
      return nullptr;
    node* b = free_;
    free_ = b->next;
    if (++in_use_ > high_water_)
      high_water_ = in_use_;
    return b;
  }
  // Returns a block; p must be one of this pool's (asserted). nullptr does nothing.
  void deallocate(void* p, std::size_t, std::size_t = alloc::natural) noexcept {
    if (!p)
      return;
    VTR_ASSERT(owns(p));
    --in_use_;
    push(p);
  }

  [[nodiscard]] std::size_t in_use() const noexcept { return in_use_; }         // blocks now
  [[nodiscard]] std::size_t high_water() const noexcept { return high_water_; } // most at once
  // Whether p points into this pool's storage.
  [[nodiscard]] bool owns(const void* p) const noexcept {
    return p >= storage_ && p < storage_ + sizeof storage_;
  }
  static constexpr std::size_t block_size = Size;
  static constexpr std::size_t block_count = Count;
  static constexpr std::size_t block_align = alloc::natural_alignment(Size) > alignof(void*)
                                                 ? alloc::natural_alignment(Size)
                                                 : alignof(void*);

private:
  struct node {
    node* next;
  };
  static constexpr std::size_t stride = (Size + block_align - 1) / block_align * block_align;
  void* block(std::size_t i) noexcept { return storage_ + i * stride; }
  void push(void* p) noexcept {
    auto* n = static_cast<node*>(p);
    n->next = free_;
    free_ = n;
  }

  static_assert(Size >= sizeof(node), "a block holds the free-list link");
  alignas(block_align) std::byte storage_[stride * Count];
  node* free_ = nullptr;       // free blocks, linked through their first word
  std::size_t in_use_ = 0;     // blocks allocated and not yet freed
  std::size_t high_water_ = 0; // the largest in_use_ seen
};

// Frame storage in size classes, each a fixed_frame_pool listed in increasing block size;
// an allocator of the family. A frame takes a block from the first class it fits that has
// one free, so allocation and release cost O(classes), never a search of free memory. A
// frame that fits no class, or finds every class it fits empty, goes to the default pool
// and is counted: a composition sized right sees none.
template <class... Pools>
class frame_pool_set {
public:
  frame_pool_set() noexcept = default;
  frame_pool_set(const frame_pool_set&) = delete;
  frame_pool_set& operator=(const frame_pool_set&) = delete;

  // From the first class that fits and has a block free, else the default pool (counted).
  void* allocate(std::size_t n, std::size_t align = alloc::natural) noexcept {
    ++allocations_;
    largest_ = std::max(largest_, n);
    void* p = std::apply(
        [n, align](auto&... pool) {
          void* r = nullptr;
          ((r = r ? r : pool.allocate(n, align)), ...);
          return r;
        },
        pools_);
    if (p)
      return p;
    ++fallbacks_;
    return alloc::default_pool::allocate(n, align);
  }
  // Back to the class that owns p, or to the default pool when none does.
  void deallocate(void* p, std::size_t n, std::size_t align = alloc::natural) noexcept {
    if (!p)
      return;
    const bool mine = std::apply(
        [p, n, align](auto&... pool) {
          return ((pool.owns(p) && (pool.deallocate(p, n, align), true)) || ...);
        },
        pools_);
    if (!mine)
      alloc::default_pool::deallocate(p, n, align);
  }

  // Blocks in use across the classes (fallback frames are not counted here).
  [[nodiscard]] std::size_t in_use() const noexcept {
    return std::apply([](const auto&... p) { return (p.in_use() + ... + 0); }, pools_);
  }
  // Frames allocated in all, those the classes could not hold, and the largest frame asked
  // for (with its trailer).
  [[nodiscard]] std::size_t allocations() const noexcept { return allocations_; }
  [[nodiscard]] std::size_t fallbacks() const noexcept { return fallbacks_; }
  [[nodiscard]] std::size_t largest() const noexcept { return largest_; }
  template <std::size_t I>
  [[nodiscard]] const auto& pool() const noexcept {
    return std::get<I>(pools_);
  }

private:
  static_assert(sizeof...(Pools) > 0);
  static constexpr bool ascending() {
    const std::size_t sizes[] = {Pools::block_size...};
    for (std::size_t i = 1; i < sizeof...(Pools); ++i)
      if (sizes[i] <= sizes[i - 1])
        return false;
    return true;
  }
  static_assert(ascending(), "size classes must be listed in increasing block size");

  std::tuple<Pools...> pools_;
  std::size_t allocations_ = 0; // see allocations(), fallbacks(), largest()
  std::size_t fallbacks_ = 0;
  std::size_t largest_ = 0;
};

static_assert(alloc::allocator<fixed_frame_pool<64, 1>>);
static_assert(alloc::allocator<frame_pool_set<fixed_frame_pool<64, 1>>>);

} // namespace vtr
