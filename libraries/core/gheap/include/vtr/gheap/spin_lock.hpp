// The lock of what a program's heaps share and seldom touch: the store's runs and map, the
// list of heaps without a thread. With alloc::local it is nothing.
//
// A sync policy that has a static `relax()` has it called while a holder is waited for: one for
// threads yields the CPU there, since the holder may be a thread that is not running.
#pragma once

#include <atomic>

namespace vtr::gheap {

// Neither recursive nor fair, and never taken in an interrupt handler.
template <class Sync, bool = Sync::is_concurrent>
class spin_lock {
public:
  void lock() noexcept {
    while (held_.exchange(true, std::memory_order_acquire))
      while (held_.load(std::memory_order_relaxed))
        if constexpr (requires { Sync::relax(); })
          Sync::relax();
  }
  void unlock() noexcept { held_.store(false, std::memory_order_release); }

private:
  typename Sync::template atomic<bool> held_{false};
};
// On one core: no lock.
template <class Sync>
class spin_lock<Sync, false> {
public:
  static void lock() noexcept {}
  static void unlock() noexcept {}
};

// Holds a lock for a scope.
template <class Lock>
struct lock_guard {
  explicit lock_guard(Lock& held) noexcept : lock(held) { lock.lock(); }
  ~lock_guard() { lock.unlock(); }
  lock_guard(const lock_guard&) = delete;
  lock_guard& operator=(const lock_guard&) = delete;
  Lock& lock;
};

} // namespace vtr::gheap
