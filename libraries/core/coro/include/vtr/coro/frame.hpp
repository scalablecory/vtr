// Coroutine frame allocation policy (decisions 0013, 0040).
//
// A coroutine takes its frame from, in order:
//   - `std::allocator_arg, a` as its first two parameters (after the object, for a member
//     coroutine): `a` is any allocator of the family (vtr/allocators: an arena, singleton
//     or not, the default pool, a single-instance pool, pages, an adapter), a
//     frame_resource, or a frame_allocator;
//   - a frame_resource_owner object as its first argument: the object's
//     coroutine_frame_resource() (a member coroutine of such a class, or a free coroutine
//     whose first parameter is a `vtr::use_frames`, the type-erased handle);
//   - otherwise alloc::default_pool, the thread-safe per-CPU bucketed pool.
//
// Every frame ends in a trailer naming how to free it, so one operator delete serves all.
// Its first word, at the frame's size rounded up to a pointer:
//   0                    the default pool                            one word
//   a frame_resource*    that resource (low bit clear)               one word
//   frame_ops* | 1       a stateless allocator, or one whose          one word
//                        deallocate does nothing (arenas)
//   frame_ops* | 3       an allocator whose deallocate needs the      two words: the
//                        object (a single-instance pool, a local      object follows
//                        pool, an adapter)
// A frame is aligned naturally (alloc::natural: its size with the trailer rounded up to a
// power of two, from 16 to 64 bytes), since a promise's operator new learns only the
// size: a frame under 64 bytes shares no cache line with another, a larger one starts on
// a line. A frame_resource must give blocks aligned at least that well (the fixed pools
// align every block to 64).
// Allocation failure is fatal (panic): frame storage is sized by the composition.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <tuple>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/panic.hpp>

namespace vtr {

// A source of coroutine frame memory with its own layout: function pointers rather than
// virtuals so it works without RTTI. The fixed pools below are frame_resources.
struct frame_resource {
  void* (*allocate)(frame_resource* self, std::size_t size) noexcept;
  void (*deallocate)(frame_resource* self, void* p, std::size_t size) noexcept;
};

// The operations of one allocator type, for frame_allocator.
struct frame_ops {
  void* (*allocate)(void* self, std::size_t size, std::size_t align) noexcept;
  void (*deallocate)(void* self, void* p, std::size_t size, std::size_t align) noexcept;
  bool needs_self; // deallocation needs the allocator object
};

class frame_allocator;
inline void* frame_allocate(std::size_t n, frame_allocator a) noexcept;

// What a frame can be allocated from.
template <class A>
concept frame_allocator_source =
    alloc::allocator<std::remove_cvref_t<A>> ||
    std::derived_from<std::remove_cvref_t<A>, frame_resource> ||
    std::same_as<std::remove_cvref_t<A>, frame_allocator>;

namespace detail {
template <class A>
inline constexpr frame_ops ops_for = {
    [](void* self, std::size_t n, std::size_t align) noexcept -> void* {
      if constexpr (alloc::is_stateless<A>)
        return A{}.allocate(n, align);
      else
        return static_cast<A*>(self)->allocate(n, align);
    },
    [](void* self, void* p, std::size_t n, std::size_t align) noexcept {
      if constexpr (alloc::deallocate_is_noop<A>)
        (void)self, (void)p, (void)n, (void)align;
      else if constexpr (alloc::is_stateless<A>)
        A{}.deallocate(p, n, align);
      else
        static_cast<A*>(self)->deallocate(p, n, align);
    },
    !alloc::deallocate_is_noop<A> && !alloc::is_stateless<A>,
};
// A frame_resource aligns its blocks naturally for any size it serves (see the top).
inline constexpr frame_ops resource_ops = {
    [](void* self, std::size_t n, std::size_t align) noexcept -> void* {
      auto* r = static_cast<frame_resource*>(self);
      return alloc::resolve_alignment(n, align) <= alloc::max_natural_alignment ? r->allocate(r, n)
                                                                                : nullptr;
    },
    [](void* self, void* p, std::size_t n, std::size_t) noexcept {
      auto* r = static_cast<frame_resource*>(self);
      r->deallocate(r, p, n);
    },
    true,
};
} // namespace detail

// A type-erased reference to a frame allocator: two words, copied freely. Default: the
// default pool. A stateful allocator is referenced and must outlive every frame taken
// from it; a stateless one (the default pool, cpu_arena, pages) may be a temporary.
// It is itself an allocator of the family, so a single-instance pool can take its block
// from whatever allocator a coroutine was given (single_instance_pool<frame_allocator>).
class frame_allocator {
public:
  constexpr frame_allocator() noexcept = default;
  constexpr frame_allocator(std::nullptr_t) noexcept {} // NOLINT(google-explicit-constructor)
  frame_allocator(frame_resource* r) noexcept // NOLINT(google-explicit-constructor)
      : self_(r), ops_(r ? &detail::resource_ops : nullptr) {}
  frame_allocator(frame_resource& r) noexcept // NOLINT(google-explicit-constructor)
      : frame_allocator(&r) {}
  template <class A>
    requires frame_allocator_source<A> &&
             (!std::derived_from<std::remove_cvref_t<A>, frame_resource>) &&
             (!std::same_as<std::remove_cvref_t<A>, frame_allocator>)
  frame_allocator(A&& a) noexcept { // NOLINT(google-explicit-constructor)
    using T = std::remove_cvref_t<A>;
    if constexpr (std::same_as<T, alloc::default_pool>) {
      // the default: no ops
    } else if constexpr (alloc::is_stateless<T>) {
      ops_ = &detail::ops_for<T>;
    } else {
      static_assert(std::is_lvalue_reference_v<A>,
                    "a stateful allocator is referenced: pass an lvalue that outlives the frames");
      self_ = const_cast<T*>(&a); // NOLINT(cppcoreguidelines-pro-type-const-cast)
      ops_ = &detail::ops_for<T>;
    }
  }

  void* allocate(std::size_t n, std::size_t align = alloc::natural) noexcept {
    return ops_ ? ops_->allocate(self_, n, align) : alloc::default_pool::allocate(n, align);
  }
  void deallocate(void* p, std::size_t n, std::size_t align = alloc::natural) noexcept {
    if (ops_)
      ops_->deallocate(self_, p, n, align);
    else
      alloc::default_pool::deallocate(p, n, align);
  }

  [[nodiscard]] bool is_default() const noexcept { return !ops_; }
  // So a frame_allocator passed first names the frame's allocator (frame_resource_owner).
  [[nodiscard]] frame_allocator coroutine_frame_resource() const noexcept { return *this; }
  friend bool operator==(const frame_allocator&, const frame_allocator&) noexcept = default;

private:
  friend void* frame_allocate(std::size_t, frame_allocator) noexcept;
  void* self_ = nullptr;
  const frame_ops* ops_ = nullptr;
};

// The handle a free coroutine takes first to name its frame's allocator:
//   task<void> session(vtr::use_frames, stream s);
//   session(arena, std::move(s));  session({}, s);  session(&fixed_pool, s);
using use_frames = frame_allocator;

// A class whose member coroutines take their frames from the allocator it names, without
// an allocator argument on each: C++ passes the object to the promise's operator new as
// its first argument.
template <class T>
concept frame_resource_owner = requires(const T& t) {
  { t.coroutine_frame_resource() } noexcept -> std::convertible_to<frame_allocator>;
};

inline constexpr std::size_t frame_word = sizeof(void*);

inline std::size_t frame_offset(std::size_t n) noexcept {
  return (n + frame_word - 1) / frame_word * frame_word;
}

// A frame of n bytes plus its trailer, from `a`. Panics when out of memory.
inline void* frame_allocate(std::size_t n, frame_allocator a) noexcept {
  const std::size_t off = frame_offset(n);
  void* p;
  std::uintptr_t tag;
  const void* self = nullptr;
  if (!a.ops_) {
    p = alloc::default_pool::allocate(off + frame_word);
    tag = 0;
  } else if (a.ops_ == &detail::resource_ops) {
    auto* r = static_cast<frame_resource*>(a.self_);
    p = r->allocate(r, off + frame_word);
    tag = reinterpret_cast<std::uintptr_t>(r);
  } else if (!a.ops_->needs_self) {
    p = a.ops_->allocate(a.self_, off + frame_word, alloc::natural);
    tag = reinterpret_cast<std::uintptr_t>(a.ops_) | 1;
  } else {
    p = a.ops_->allocate(a.self_, off + 2 * frame_word, alloc::natural);
    tag = reinterpret_cast<std::uintptr_t>(a.ops_) | 3;
    self = a.self_;
  }
  if (!p)
    vtr::panic("coroutine frame allocation failed");
  auto* t = static_cast<std::byte*>(p) + off;
  std::memcpy(t, &tag, sizeof tag);
  if (tag & 2)
    std::memcpy(t + frame_word, &self, sizeof self);
  return p;
}

inline void frame_deallocate(void* p, std::size_t n) noexcept {
  const std::size_t off = frame_offset(n);
  auto* t = static_cast<std::byte*>(p) + off;
  std::uintptr_t tag;
  std::memcpy(&tag, t, sizeof tag);
  if (tag == 0) {
    alloc::default_pool::deallocate(p, off + frame_word);
  } else if (!(tag & 1)) {
    auto* r = reinterpret_cast<frame_resource*>(tag);
    r->deallocate(r, p, off + frame_word);
  } else {
    const auto* ops = reinterpret_cast<const frame_ops*>(tag & ~std::uintptr_t{3});
    if (tag & 2) {
      void* self;
      std::memcpy(&self, t + frame_word, sizeof self);
      ops->deallocate(self, p, off + 2 * frame_word, alloc::natural);
    } else {
      ops->deallocate(nullptr, p, off + frame_word, alloc::natural);
    }
  }
}

namespace detail {

// For frame_pool_set's fallback and other users of "the profile default".
inline void* default_frame_allocate(std::size_t n) noexcept {
  return alloc::default_pool::allocate(n);
}
inline void default_frame_deallocate(void* p, std::size_t n) noexcept {
  alloc::default_pool::deallocate(p, n);
}

template <class... Args>
inline constexpr bool leads_with_allocator_arg = false;
template <class First, class... Rest>
inline constexpr bool leads_with_allocator_arg<First, Rest...> =
    std::is_same_v<std::remove_cvref_t<First>, std::allocator_arg_t>;

// Mixin for promise types: the allocation order at the top of this header.
struct frame_allocation {
  static void* operator new(std::size_t n) { return frame_allocate(n, frame_allocator{}); }
  template <class Self, class... Args>
    requires frame_resource_owner<std::remove_cvref_t<Self>> &&
             (!leads_with_allocator_arg<Args...>)
  static void* operator new(std::size_t n, Self& self, Args&...) {
    return frame_allocate(n, frame_allocator(self.coroutine_frame_resource()));
  }
  template <class A, class... Args>
    requires frame_allocator_source<A>
  static void* operator new(std::size_t n, std::allocator_arg_t, A& a, Args&...) {
    return frame_allocate(n, frame_allocator(a));
  }
  template <class Self, class A, class... Args>
    requires frame_allocator_source<A>
  static void* operator new(std::size_t n, Self&, std::allocator_arg_t, A& a, Args&...) {
    return frame_allocate(n, frame_allocator(a));
  }
  static void operator delete(void* p, std::size_t n) noexcept { frame_deallocate(p, n); }
};

} // namespace detail

// Fixed-capacity frame storage: Count blocks of up to Size bytes each, no heap.
// Exhaustion panics like any frame allocation failure; size it for the worst case.
template <std::size_t Size, std::size_t Count>
class fixed_frame_pool : public frame_resource {
public:
  fixed_frame_pool() noexcept : frame_resource{&do_allocate, &do_deallocate} {
    for (std::size_t i = 0; i < Count; ++i)
      push(block(i));
  }
  fixed_frame_pool(const fixed_frame_pool&) = delete;
  fixed_frame_pool& operator=(const fixed_frame_pool&) = delete;

  [[nodiscard]] std::size_t in_use() const noexcept { return in_use_; }
  [[nodiscard]] std::size_t high_water() const noexcept { return high_water_; }
  [[nodiscard]] bool owns(const void* p) const noexcept {
    return p >= storage_ && p < storage_ + sizeof storage_;
  }
  static constexpr std::size_t block_size = Size;
  static constexpr std::size_t block_count = Count;

private:
  struct node {
    node* next;
  };
  void* block(std::size_t i) noexcept { return storage_ + i * Size; }
  void push(void* p) noexcept {
    auto* n = static_cast<node*>(p);
    n->next = free_;
    free_ = n;
  }
  static void* do_allocate(frame_resource* self, std::size_t n) noexcept {
    auto* pool = static_cast<fixed_frame_pool*>(self);
    if (n > Size || !pool->free_)
      return nullptr;
    node* b = pool->free_;
    pool->free_ = b->next;
    if (++pool->in_use_ > pool->high_water_)
      pool->high_water_ = pool->in_use_;
    return b;
  }
  static void do_deallocate(frame_resource* self, void* p, std::size_t) noexcept {
    auto* pool = static_cast<fixed_frame_pool*>(self);
    VTR_ASSERT(p >= pool->storage_ && p < pool->storage_ + sizeof pool->storage_);
    --pool->in_use_;
    pool->push(p);
  }

  // Every block aligned to 64, so any frame it holds is aligned naturally.
  static_assert(Size % alloc::max_natural_alignment == 0,
                "block size must be a multiple of 64 (frames are aligned naturally)");
  alignas(alloc::max_natural_alignment) std::byte storage_[Size * Count];
  node* free_ = nullptr;
  std::size_t in_use_ = 0;
  std::size_t high_water_ = 0;
};

// Frame storage in size classes, each a fixed_frame_pool listed in increasing block size.
// A frame takes a block from the first class it fits that has one free, so allocation and
// release cost O(classes), never a search of free memory. A frame that fits no class, or
// finds every class it fits empty, goes to `fallback` (nullptr: the default pool) and is
// counted: a composition sized right sees none.
template <class... Pools>
class frame_pool_set : public frame_resource {
public:
  explicit frame_pool_set(frame_resource* fallback = nullptr) noexcept
      : frame_resource{&do_allocate, &do_deallocate}, fallback_(fallback) {}
  frame_pool_set(const frame_pool_set&) = delete;
  frame_pool_set& operator=(const frame_pool_set&) = delete;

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

  static void* do_allocate(frame_resource* self, std::size_t n) noexcept {
    auto* s = static_cast<frame_pool_set*>(self);
    ++s->allocations_;
    s->largest_ = std::max(s->largest_, n);
    void* p = std::apply(
        [n](auto&... pool) {
          void* r = nullptr;
          ((r = r ? r : pool.allocate(&pool, n)), ...);
          return r;
        },
        s->pools_);
    if (p)
      return p;
    ++s->fallbacks_;
    return s->fallback_ ? s->fallback_->allocate(s->fallback_, n)
                        : detail::default_frame_allocate(n);
  }
  static void do_deallocate(frame_resource* self, void* p, std::size_t n) noexcept {
    auto* s = static_cast<frame_pool_set*>(self);
    const bool mine = std::apply(
        [p, n](auto&... pool) {
          return ((pool.owns(p) && (pool.deallocate(&pool, p, n), true)) || ...);
        },
        s->pools_);
    if (mine)
      return;
    if (s->fallback_)
      s->fallback_->deallocate(s->fallback_, p, n);
    else
      detail::default_frame_deallocate(p, n);
  }

  std::tuple<Pools...> pools_;
  frame_resource* fallback_;
  std::size_t allocations_ = 0;
  std::size_t fallbacks_ = 0;
  std::size_t largest_ = 0;
};

} // namespace vtr
