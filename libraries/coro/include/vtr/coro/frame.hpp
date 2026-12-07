// Coroutine frame allocation policy (decision 0013).
//
// Every frame carries one trailing pointer naming the frame_resource that allocated it
// (nullptr for the profile default), so frames from different resources can be freed
// through one operator delete. The default is ::operator new in hosted builds and the
// platform-supplied vtr_frame_allocate/vtr_frame_deallocate in freestanding builds.
// Allocation failure is fatal (panic): frame storage is sized by the composition.
#pragma once

#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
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
// parameter for member coroutines).
struct frame_allocation {
  static void* operator new(std::size_t n) { return frame_allocate(n, nullptr); }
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
  static constexpr std::size_t block_size = Size;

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

} // namespace vtr
