// Coroutine frame allocation policy (decision 0013).
//
// Every frame carries one trailing pointer naming the frame_resource that allocated it
// (nullptr for the profile default), so frames from different resources can be freed
// through one operator delete. The default is ::operator new in hosted builds and the
// platform-supplied vtr_frame_allocate/vtr_frame_deallocate in freestanding builds.
// Allocation failure is fatal (panic): frame storage is sized by the composition.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <tuple>
#include <type_traits>
#include <vtr/core/panic.hpp>

#if !__STDC_HOSTED__
extern "C" void* vtr_frame_allocate(std::size_t size) noexcept;
extern "C" void vtr_frame_deallocate(void* p, std::size_t size) noexcept;
#endif

namespace vtr {

// A source of coroutine frame memory. Function pointers rather than virtuals so it works
// without RTTI and has a fixed layout.
struct frame_resource {
  void* (*allocate)(frame_resource* self, std::size_t size) noexcept;
  void (*deallocate)(frame_resource* self, void* p, std::size_t size) noexcept;
};

// A class whose member coroutines take their frames from a resource it names, without an
// allocator argument on each of them: C++ passes the object to the promise's operator new
// as the first argument. nullptr means the profile default.
template <class T>
concept frame_resource_owner = requires(const T& t) {
  { t.coroutine_frame_resource() } noexcept -> std::same_as<frame_resource*>;
};

// The same for a free coroutine: its first parameter, taken by value, names the resource.
//   task<void> session(vtr::use_frames, stream s);   session({&pool}, std::move(s));
struct use_frames {
  frame_resource* resource = nullptr;
  [[nodiscard]] frame_resource* coroutine_frame_resource() const noexcept { return resource; }
};

namespace detail {

inline constexpr std::size_t frame_trailer = sizeof(frame_resource*);

inline std::size_t frame_total(std::size_t n) noexcept {
  return (n + alignof(frame_resource*) - 1) / alignof(frame_resource*) * alignof(frame_resource*) +
         frame_trailer;
}

inline void* default_frame_allocate(std::size_t n) noexcept {
#if __STDC_HOSTED__
  return ::operator new(n, std::nothrow);
#else
  return vtr_frame_allocate(n);
#endif
}

inline void default_frame_deallocate(void* p, std::size_t n) noexcept {
#if __STDC_HOSTED__
  ::operator delete(p, n);
#else
  vtr_frame_deallocate(p, n);
#endif
}

inline void* frame_allocate(std::size_t n, frame_resource* r) noexcept {
  std::size_t total = frame_total(n);
  void* p = r ? r->allocate(r, total) : default_frame_allocate(total);
  if (!p)
    vtr::panic("coroutine frame allocation failed");
  std::memcpy(static_cast<std::byte*>(p) + total - frame_trailer, &r, sizeof r);
  return p;
}

inline void frame_deallocate(void* p, std::size_t n) noexcept {
  std::size_t total = frame_total(n);
  frame_resource* r;
  std::memcpy(&r, static_cast<std::byte*>(p) + total - frame_trailer, sizeof r);
  if (r)
    r->deallocate(r, p, total);
  else
    default_frame_deallocate(p, total);
}

// Mixin for promise types: default allocation, or `std::allocator_arg, frame_resource&`
// as the first two coroutine parameters (also accepted after an implicit object
// parameter for member coroutines), or, for a member coroutine of a
// frame_resource_owner, the object's resource.
struct frame_allocation {
  static void* operator new(std::size_t n) { return frame_allocate(n, nullptr); }
  template <class Self, class... Args>
    requires frame_resource_owner<std::remove_cvref_t<Self>> &&
             (sizeof...(Args) == 0 ||
              !std::is_same_v<std::remove_cvref_t<std::tuple_element_t<0, std::tuple<Args...>>>,
                              std::allocator_arg_t>)
  static void* operator new(std::size_t n, Self& self, Args&...) {
    return frame_allocate(n, self.coroutine_frame_resource());
  }
  template <class... Args>
  static void* operator new(std::size_t n, std::allocator_arg_t, frame_resource& r, Args&...) {
    return frame_allocate(n, &r);
  }
  template <class Self, class... Args>
  static void* operator new(std::size_t n, Self&, std::allocator_arg_t, frame_resource& r,
                            Args&...) {
    return frame_allocate(n, &r);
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

  static_assert(Size % alignof(std::max_align_t) == 0, "block size must keep frame alignment");
  alignas(std::max_align_t) std::byte storage_[Size * Count];
  node* free_ = nullptr;
  std::size_t in_use_ = 0;
  std::size_t high_water_ = 0;
};

// Frame storage in size classes, each a fixed_frame_pool listed in increasing block size.
// A frame takes a block from the first class it fits that has one free, so allocation and
// release cost O(classes), never a search of free memory. A frame that fits no class, or
// finds every class it fits empty, goes to `fallback` (nullptr: the profile default, which
// must not itself be this set) and is counted: a composition sized right sees none.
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
