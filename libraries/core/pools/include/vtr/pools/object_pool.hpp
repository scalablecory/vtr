// A typed object pool that grows by slabs (decision 0113 item 9): objects of type T built in
// place in the buffers of a paged_buffer_pool<A> (paged_buffer_pool.hpp), each owned by a
// move-only pool_ptr<T>.
//
// object_pool<T, A = alloc::pages> takes nothing until the first acquire. Its slabs, their
// records from alloc::default_pool, the growth and the give-back with one spare are the
// paged pool's: a slot is sizeof(T) rounded up to buffer_pool::alignment (64 bytes), so a
// page of A holds 64 / ceil(sizeof(T) / 64) of them at least and a slab four at least.
// Without memory the program ends (decision 0295). When A has a limit (alloc::limited) and
// it is reached, acquire returns an empty handle and constructs nothing (counted in
// stats().acquire_failures).
//
// Ownership: a pool_ptr destroys its object and gives its slot back when reset or destroyed;
// it must not outlive its pool, and every object must be destroyed before the pool is (the
// destructor asserts none is live; it then gives every slab back). A must outlive the pool
// (a stateful one as alloc::allocator_ref). Single core: no synchronization.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace vtr {

template <class T, alloc::allocator A>
class object_pool;

// Unique owner of one pooled object; destroying it destroys the object and frees the slot.
template <class T>
class pool_ptr {
public:
  pool_ptr() noexcept = default;
  pool_ptr(pool_ptr&& other) noexcept
      : p_(std::exchange(other.p_, nullptr)), release_(other.release_), ctx_(other.ctx_) {}
  pool_ptr& operator=(pool_ptr&& other) noexcept {
    if (this != &other) {
      reset();
      p_ = std::exchange(other.p_, nullptr);
      release_ = other.release_;
      ctx_ = other.ctx_;
    }
    return *this;
  }
  ~pool_ptr() { reset(); }
  // Destroys the object and returns its slot to the pool; a no-op when empty.
  void reset() noexcept {
    if (p_ == nullptr)
      return;
    T* object = std::exchange(p_, nullptr);
    object->~T();
    release_(ctx_, reinterpret_cast<std::byte*>(object));
  }
  T* get() const noexcept { return p_; }
  T* operator->() const noexcept { return p_; }
  T& operator*() const noexcept { return *p_; }
  explicit operator bool() const noexcept { return p_ != nullptr; }

private:
  template <class U, alloc::allocator B>
  friend class object_pool;
  pool_ptr(T* p, release_fn release, void* ctx) noexcept : p_(p), release_(release), ctx_(ctx) {}
  T* p_ = nullptr;               // the object; null when empty
  release_fn release_ = nullptr; // gives the slot back: the slot's lease's release function
  void* ctx_ = nullptr;          // that lease's context (the slot's slab), passed to release_
};

// Objects of type T in slots from a growing pool (this header's comment).
template <class T, alloc::allocator A = alloc::pages>
class object_pool {
public:
  static_assert(alignof(T) <= buffer_pool::alignment, "a slot is aligned to 64 bytes");
  static_assert(std::in_range<std::uint32_t>(sizeof(T)), "a slot's size is a 32-bit count");

  // An empty pool over `source`, which must outlive it. Takes nothing until the first
  // acquire. Constant: a pool with static storage needs no initializer code.
  constexpr explicit object_pool(A source = A{}) noexcept
      : slots_(static_cast<std::uint32_t>(sizeof(T)), source) {}
  object_pool(const object_pool&) = delete;
  object_pool& operator=(const object_pool&) = delete;

  // Constructs a T from `args` in a free slot, growing by a slab when none is free; an
  // empty handle, with nothing constructed, only when A has a limit and it is reached.
  // Throws what T's constructor throws, after giving the slot back.
  template <class... Args>
  [[nodiscard]] pool_ptr<T>
  acquire(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
    lease slot = slots_.try_acquire();
    if constexpr (alloc::can_refuse<A>)
      if (slot.empty())
        return {};
    T* object = ::new (static_cast<void*>(slot.storage())) T(std::forward<Args>(args)...);
    const lease::raw parts = slot.detach();
    return pool_ptr<T>(object, parts.release, parts.ctx);
  }

  // Objects constructed and not yet destroyed.
  [[nodiscard]] std::size_t live() const noexcept { return slots_.stats().live_bytes / sizeof(T); }
  // The slots' accounting, in bytes of sizeof(T) each, and the slabs taken and given back.
  [[nodiscard]] const pool_stats& stats() const noexcept { return slots_.stats(); }
  [[nodiscard]] const slab_stats& slabs() const noexcept { return slots_.slabs(); }
  // Slots in one slab.
  [[nodiscard]] std::uint32_t slots_per_slab() const noexcept { return slots_.buffers_per_slab(); }
  // The allocator the pool takes from.
  [[nodiscard]] A& source() noexcept { return slots_.source(); }

private:
  paged_buffer_pool<A> slots_; // a slot per object; its destructor asserts none is leased
};

} // namespace vtr
