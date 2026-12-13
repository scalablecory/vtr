// Fixed-capacity typed object pool with move-only handles. No allocation after
// construction; acquire returns an empty handle when exhausted.
//
// The N slots live inside the pool. Every object must be destroyed (its handle reset, or
// destroy() called) before the pool is (the destructor asserts none is live), and a handle
// must not outlive its pool. Single-core: no synchronization.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>
#include <vtr/core/panic.hpp>

namespace vtr {

template <class T, std::size_t N>
class object_pool;

// Unique owner of one pooled object; destroying it destroys the object and frees the slot.
template <class T>
class pool_ptr {
public:
  pool_ptr() noexcept = default;
  pool_ptr(pool_ptr&& o) noexcept
      : p_(std::exchange(o.p_, nullptr)), back_(o.back_), ctx_(o.ctx_) {}
  pool_ptr& operator=(pool_ptr&& o) noexcept {
    if (this != &o) {
      reset();
      p_ = std::exchange(o.p_, nullptr);
      back_ = o.back_;
      ctx_ = o.ctx_;
    }
    return *this;
  }
  ~pool_ptr() { reset(); }
  // Destroys the object and returns its slot to the pool; a no-op when empty.
  void reset() noexcept {
    if (p_)
      back_(ctx_, std::exchange(p_, nullptr));
  }
  T* get() const noexcept { return p_; }
  T* operator->() const noexcept { return p_; }
  T& operator*() const noexcept { return *p_; }
  explicit operator bool() const noexcept { return p_ != nullptr; }

private:
  template <class U, std::size_t M>
  friend class object_pool;
  pool_ptr(T* p, void (*back)(void*, T*) noexcept, void* ctx) noexcept
      : p_(p), back_(back), ctx_(ctx) {}
  T* p_ = nullptr;                             // the object; null when empty
  void (*back_)(void*, T*) noexcept = nullptr; // returns p_ to its pool (object_pool::back)
  void* ctx_ = nullptr;                        // the owning pool, passed to back_
};

// N slots for objects of type T, constructed in place on create or acquire.
template <class T, std::size_t N>
class object_pool {
public:
  object_pool() noexcept {
    for (std::size_t i = N; i-- > 0;) {
      slots_[i].next = free_;
      free_ = &slots_[i];
    }
  }
  object_pool(const object_pool&) = delete;
  object_pool& operator=(const object_pool&) = delete;
  ~object_pool() { VTR_ASSERT(live_ == 0); }

  // Constructs a T from `args` in a free slot; null when every slot is live. The caller
  // owns the object until it passes it to destroy(). T's constructor must not throw.
  template <class... Args>
  [[nodiscard]] T* create(Args&&... args) noexcept {
    if (!free_)
      return nullptr;
    slot* s = free_;
    free_ = s->next;
    s->live = true;
    ++live_;
    return ::new (static_cast<void*>(s->storage)) T(std::forward<Args>(args)...);
  }
  // Destroys an object create() returned and frees its slot. A pointer that is not a live
  // slot of this pool fails an assertion.
  void destroy(T* p) noexcept {
    slot* s = slot_of(p);
    VTR_ASSERT(s->live);
    p->~T();
    s->live = false;
    s->next = free_;
    free_ = s;
    --live_;
  }
  // create() wrapped in a handle that destroys the object when reset or destroyed; an
  // empty handle when every slot is live.
  template <class... Args>
  [[nodiscard]] pool_ptr<T> acquire(Args&&... args) noexcept {
    T* p = create(std::forward<Args>(args)...);
    return p ? pool_ptr<T>(p, &back, this) : pool_ptr<T>();
  }

  [[nodiscard]] std::size_t live() const noexcept { return live_; }
  static constexpr std::size_t capacity() noexcept { return N; }

private:
  struct slot {
    alignas(T) std::byte storage[sizeof(T)];
    slot* next = nullptr;
    bool live = false;
  };
  slot* slot_of(T* p) noexcept {
    auto* b = reinterpret_cast<std::byte*>(p);
    auto* base = reinterpret_cast<std::byte*>(slots_);
    VTR_ASSERT(b >= base && b < base + sizeof slots_ && (b - base) % sizeof(slot) == 0);
    return reinterpret_cast<slot*>(b);
  }
  static void back(void* ctx, T* p) noexcept { static_cast<object_pool*>(ctx)->destroy(p); }

  slot slots_[N];
  slot* free_ = nullptr; // the free slots, linked through slot::next
  std::size_t live_ = 0; // objects constructed and not yet destroyed
};

} // namespace vtr
