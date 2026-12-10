// The allocator concept shared by the allocator family (decision 0040), and the
// synchronization policies the family's data structures take.
//
//   void* allocate(std::size_t size) noexcept;           nullptr when out of memory
//   void deallocate(void* p, std::size_t size) noexcept; size: the size given to allocate
//
// Every allocator of the family returns memory aligned to `alignment` (16 bytes, the
// default `new` alignment, which coroutine frames need). A type whose deallocate never
// frees anything says so with `static constexpr bool deallocate_is_noop = true` (arenas):
// callers may then skip the call. A stateless allocator (an empty class, default
// constructible) names shared state, so any object of it frees what another allocated.
#pragma once

#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace vtr::alloc {

inline constexpr std::size_t alignment = 16;

// Allocation only (the untracked page allocator, which cannot give memory back).
template <class A>
concept allocation_source = requires(A& a, std::size_t n) {
  { a.allocate(n) } noexcept -> std::same_as<void*>;
};

template <class A>
concept allocator = allocation_source<A> && requires(A& a, void* p, std::size_t n) {
  { a.deallocate(p, n) } noexcept -> std::same_as<void>;
};

template <class A>
inline constexpr bool deallocate_is_noop = requires {
  requires A::deallocate_is_noop;
};

template <class A>
inline constexpr bool is_stateless = std::is_empty_v<A> && std::is_default_constructible_v<A>;

// A stateful allocator held by reference, so it can be the source of another allocator
// (arena<allocator_ref<bucket_pool<...>>>). The referenced allocator must outlive it.
template <allocation_source A>
class allocator_ref {
public:
  static constexpr bool deallocate_is_noop = vtr::alloc::deallocate_is_noop<A>;
  constexpr allocator_ref(A& a) noexcept : a_(&a) {} // NOLINT(google-explicit-constructor)
  void* allocate(std::size_t n) noexcept { return a_->allocate(n); }
  void deallocate(void* p, std::size_t n) noexcept
    requires allocator<A>
  {
    a_->deallocate(p, n);
  }
  [[nodiscard]] A& get() const noexcept { return *a_; }
  friend bool operator==(allocator_ref, allocator_ref) noexcept = default;

private:
  A* a_;
};

// Frees `p` to `a` unless a's deallocate does nothing (or a cannot deallocate).
template <class A>
void release_to(A& a, void* p, std::size_t n) noexcept {
  if constexpr (allocator<A> && !deallocate_is_noop<A>)
    a.deallocate(p, n);
}

// Synchronization policies. `concurrent` is std::atomic; `local` has the same interface
// with plain loads and stores, for structures one CPU (or thread) owns. One algorithm
// serves both, and the local instantiation has no atomic instructions.
struct concurrent {
  static constexpr bool is_concurrent = true;
  template <class T>
  using atomic = std::atomic<T>;
};

struct local {
  static constexpr bool is_concurrent = false;
  template <class T>
  class atomic {
  public:
    constexpr atomic() noexcept = default;
    constexpr atomic(T v) noexcept : v_(v) {} // NOLINT(google-explicit-constructor)
    atomic(const atomic&) = delete;
    atomic& operator=(const atomic&) = delete;
    T load(std::memory_order = std::memory_order_seq_cst) const noexcept { return v_; }
    void store(T v, std::memory_order = std::memory_order_seq_cst) noexcept { v_ = v; }
    T exchange(T v, std::memory_order = std::memory_order_seq_cst) noexcept {
      T old = v_;
      v_ = v;
      return old;
    }
    T fetch_add(T d, std::memory_order = std::memory_order_seq_cst) noexcept
      requires std::is_integral_v<T>
    {
      T old = v_;
      v_ = static_cast<T>(v_ + d);
      return old;
    }
    bool compare_exchange_weak(T& expected, T desired,
                               std::memory_order = std::memory_order_seq_cst,
                               std::memory_order = std::memory_order_seq_cst) noexcept {
      if (v_ == expected) {
        v_ = desired;
        return true;
      }
      expected = v_;
      return false;
    }
    bool compare_exchange_strong(T& expected, T desired,
                                 std::memory_order a = std::memory_order_seq_cst,
                                 std::memory_order b = std::memory_order_seq_cst) noexcept {
      return compare_exchange_weak(expected, desired, a, b);
    }

  private:
    T v_{};
  };
};

template <class S>
concept sync_policy = requires { S::is_concurrent; };

} // namespace vtr::alloc
