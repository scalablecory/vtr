// Coroutine frame allocation policy (decisions 0013, 0040).
//
// A coroutine takes its frame from, in order:
//   - `std::allocator_arg, a` as its first two parameters (after the object, for a member
//     coroutine): `a` is any allocator of the family (vtr/allocators: the default pool, a
//     single-instance pool, pages, an adapter) or of your own, its type a template argument:
//         template <class A> task<int> child(std::allocator_arg_t, A& a, int x);
//   - its object's coroutine_frame_allocator(), for a member coroutine of a
//     frame_allocator_owner: a reference to a stateful allocator, or a stateless one;
//   - otherwise alloc::default_pool, the thread-safe per-CPU bucketed pool.
// Something else in either of the first two places is a compile error; a private
// coroutine_frame_allocator() is one too, but in a few classes, final ones above all, it is
// not seen (the README's hazards). alloc::arena (the `arena` component) is something else: it
// frees nothing before all of it, while the pool takes each frame back when its coroutine
// ends, for the next one.
// Allocators are passed by type, never erased (the family's only type erasure is the pmr
// adapter): a function that calls children passes its own `a` on, or a single-instance
// pool over it for a child called in a loop.
//
// operator delete learns only the frame's address and size, so the allocating overload,
// which knows the type, ends every frame in a trailer saying how to free it. Its first
// word, at the frame's size rounded up to a pointer:
//   0                    the default pool                            one word
//   1                    nothing to free: A's deallocate does nothing  one word
//                        (alloc::cpu_bump, a single-instance pool): no call
//   &ops_for<A> | 1      A stateless                                 one word
//   &ops_for<A> | 3      A stateful: the object's address follows      two words
// detail::ops_for<A> is a constant per allocator type holding its deallocate function
// (aligned to a pointer, so &ops_for<A> | 1 is never 1).
// A frame is aligned naturally (alloc::natural: its size with the trailer rounded up to a
// power of two, from 16 to 64 bytes), since the size is all operator new is given: a frame
// under 64 bytes shares no cache line with another, a larger one starts on a line.
// There is no frame pool of fixed classes: the default pool's per-CPU buckets serve frames
// as they serve everything else, growing from the pages and giving empty chunks back
// (decision 0113 items 9 and 10). A coroutine's call always has its frame: without memory the
// program has ended, in the allocator (decision 0295). An allocator with a limit
// (alloc::can_refuse) is the exception: a call past it throws `out_of_space`.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <tuple> // std::allocator_arg_t, which tuple's allocator constructors take
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/failure.hpp>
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

namespace detail {
// A frame past an allocator's limit, out of line and cold.
[[noreturn, gnu::cold, gnu::noinline]] inline void frame_refused() {
  vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
}
} // namespace detail

// A frame of `size` bytes plus its trailer, from `source`; nullptr past the limit of a
// `source` that has one.
template <frame_allocator_source A>
VTR_ALLOC_FORCE_INLINE inline void* frame_try_allocate(std::size_t size, A&& source) noexcept {
  using T = std::remove_cvref_t<A>;
  const std::size_t off = frame_offset(size);
  void* p;
  std::uintptr_t tag;
  if constexpr (std::same_as<T, alloc::default_pool>) {
    p = alloc::default_pool::allocate(off + frame_word);
    tag = detail::frame_tag_default;
  } else if constexpr (alloc::deallocate_is_noop<T>) {
    p = source.allocate(off + frame_word, alloc::natural);
    tag = detail::frame_tag_nothing;
  } else if constexpr (!detail::frame_needs_self<T>) {
    p = source.allocate(off + frame_word, alloc::natural);
    tag = reinterpret_cast<std::uintptr_t>(&detail::ops_for<T>) | 1;
  } else {
    static_assert(std::is_lvalue_reference_v<A>,
                  "a stateful allocator is referenced: pass an lvalue that outlives the frames");
    p = source.allocate(off + 2 * frame_word, alloc::natural);
    tag = reinterpret_cast<std::uintptr_t>(&detail::ops_for<T>) | 3;
  }
  if constexpr (alloc::can_refuse<T>)
    if (!p) [[unlikely]]
      return nullptr;
  auto* t = static_cast<std::byte*>(p) + off;
  std::memcpy(t, &tag, sizeof tag);
  if constexpr (!std::same_as<T, alloc::default_pool> && detail::frame_needs_self<T>) {
    const void* self = __builtin_addressof(source); // std::addressof without <memory>'s <ostream>
    std::memcpy(t + frame_word, &self, sizeof self);
  }
  return p;
}

// A frame of n bytes plus its trailer, from `a`. Throws: `out_of_space` (`no_space`) past
// the limit of an `a` that has one: the coroutine's call throws and nothing of it runs (its
// by-value arguments were already made at the call site).
template <frame_allocator_source A>
VTR_ALLOC_FORCE_INLINE inline void* frame_allocate(std::size_t n,
                                                   A&& a) noexcept(!alloc::can_refuse<A>) {
  void* p = frame_try_allocate(n, static_cast<A&&>(a));
  if constexpr (alloc::can_refuse<A>)
    if (!p) [[unlikely]]
      detail::frame_refused();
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

template <class T>
concept gives_frame_allocator = requires(T& t) { t.coroutine_frame_allocator(); };
// Whether T has a member of that name that cannot be called so: a private one, one with
// arguments, or one whose constraints T does not meet (nothing tells these apart). They hide
// it from a call but not from the lookup of its name, which finds two in a class derived from
// T and from another with such a member, and so fails.
struct also_named {
  int coroutine_frame_allocator;
};
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnon-virtual-dtor" // of T's; none is ever made
template <class T>
struct named_twice : T, also_named {};
#pragma GCC diagnostic pop
// What named_twice can derive from. Of the rest (a final class, a union, one whose virtual
// destructor it cannot reach) only a member that can be called is seen.
template <class T>
concept lookup_base = std::is_class_v<T> && requires { sizeof(T); } && !std::is_final_v<T> &&
                      (!std::has_virtual_destructor_v<T> || std::is_destructible_v<T>);
template <class T>
concept hides_frame_allocator =
    lookup_base<T> && !requires { &named_twice<std::remove_cv_t<T>>::coroutine_frame_allocator; };
// A class that names an allocator for its member coroutines, whether or not it does so as
// frame_allocator_owner asks.
template <class T>
concept names_frame_allocator = gives_frame_allocator<T> || hides_frame_allocator<T>;

// Fails to compile when A is no alloc::allocator, with what it lacks: the coroutine named
// it for its frame, and the default pool in its place would be a silent surprise.
template <class A>
consteval void check_frame_allocator() {
  using T = std::remove_cvref_t<A>;
  constexpr bool allocates = requires(T& a, std::size_t n) {
    { a.allocate(n, n) } -> std::same_as<void*>;
  };
  constexpr bool frees = requires(T& a, void* p, std::size_t n) {
    { a.deallocate(p, n, n) } -> std::same_as<void>;
  };
  static_assert(allocates, "a coroutine's frame allocator lacks "
                           "void* allocate(std::size_t size, std::size_t align) noexcept");
  static_assert(frees, "a coroutine's frame allocator lacks "
                       "void deallocate(void* p, std::size_t size, std::size_t align) noexcept "
                       "(an alloc::arena, which frees only as a whole, holds no frames)");
  if constexpr (allocates)
    static_assert(
        requires(T& a, std::size_t n) {
          { a.allocate(n, n) } noexcept;
        }, "a coroutine's frame allocator has an allocate that is not noexcept");
  if constexpr (frees)
    static_assert(
        requires(T& a, void* p, std::size_t n) {
          { a.deallocate(p, n, n) } noexcept;
        }, "a coroutine's frame allocator has a deallocate that is not noexcept");
}
// The same for a class that names one with coroutine_frame_allocator().
template <class Owner>
consteval void check_frame_allocator_owner() {
  static_assert(gives_frame_allocator<Owner>,
                "a coroutine's promise cannot call coroutine_frame_allocator(): it is not "
                "public, takes arguments, or has constraints that are not met (return an "
                "alloc::default_pool where the class has no allocator of its own)");
  if constexpr (gives_frame_allocator<Owner>) {
    using returned = decltype(std::declval<Owner&>().coroutine_frame_allocator());
    check_frame_allocator<returned>();
    static_assert(noexcept(std::declval<Owner&>().coroutine_frame_allocator()),
                  "coroutine_frame_allocator() is not noexcept");
    static_assert(std::is_lvalue_reference_v<returned> ||
                      alloc::is_stateless<std::remove_cvref_t<returned>>,
                  "coroutine_frame_allocator() returns a stateful allocator by value: return a "
                  "reference to one that outlives the frames");
  }
}

// Mixin for promise types: the allocation order at the top of this header. The operators
// are always inlined into each coroutine, where the frame size is a constant. Those that
// take an allocator accept any type and check it inside: constrained, they would leave a
// type that is no allocator to the first, and its frames to the default pool.
struct frame_allocation {
  VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t n) {
    return frame_allocate(n, alloc::default_pool{});
  }
  template <class Self, class... Args>
    requires names_frame_allocator<Self> && (!leads_with_allocator_arg<Args...>)
  VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t n, Self& self, Args&...) {
    check_frame_allocator_owner<Self>();
    if constexpr (frame_allocator_owner<Self>)
      return frame_allocate(n, self.coroutine_frame_allocator());
  }
  template <class A, class... Args>
  VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t n, std::allocator_arg_t, A& a,
                                                   Args&...) {
    check_frame_allocator<A>();
    if constexpr (frame_allocator_source<A>)
      return frame_allocate(n, a);
  }
  template <class Self, class A, class... Args>
  VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t n, Self&, std::allocator_arg_t, A& a,
                                                   Args&...) {
    check_frame_allocator<A>();
    if constexpr (frame_allocator_source<A>)
      return frame_allocate(n, a);
  }
  VTR_ALLOC_FORCE_INLINE static void operator delete(void* p, std::size_t n) noexcept {
    frame_deallocate(p, n);
  }
};

} // namespace detail

} // namespace vtr
