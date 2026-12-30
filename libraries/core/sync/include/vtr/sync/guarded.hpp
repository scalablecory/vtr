// An object that several threads use, one at a time (decision 0289):
//
//   sync::guarded<house> home;
//   home.with([&](house& it) { it.porch = wanted; });
//   const lamp porch = home.with([](const house& it) { return it.porch; });
//
// Nobody reaches the object but through with(), which calls the function while no other thread is
// in one, and gives what it returns, by value. What belongs together is done in one with():
// between two of them another thread may come.
//
// A thread that finds another one in with() stands still until that has left, its loop too. So the
// function is short, and waits for nothing: it is no coroutine. with() inside with() of the same
// object would wait for itself, and panics. In an image without an operating system the threads
// are its cores.
//
// Between the tasks of one loop no lock is needed; across a co_await, sync::mutex
// (vtr/sync/sync.hpp) keeps other tasks away.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/sync/detail/sharing.hpp>

namespace vtr::sync {

// See the top of this file. It does not move, and outlives all its users.
template <class T>
class guarded {
  static_assert(std::is_object_v<T> && !std::is_const_v<T>,
                "sync::guarded: what nobody changes needs no guard; share it as const");

public:
  // Threads may share one: net::run_on_every_core lets it pass.
  using shared_by_threads = void;

  // Makes the T of `args`. Throws: what its constructor throws.
  template <class... Args>
    requires std::is_constructible_v<T, Args...>
  explicit guarded(Args&&... args) : value_(std::forward<Args>(args)...) {}
  guarded(const guarded&) = delete;
  guarded& operator=(const guarded&) = delete;

  // Calls `use(object)` and gives what it returns. Any thread. Throws: what `use` throws, and the
  // object is then as `use` left it. Panics inside another with() of this object.
  template <class Use>
  auto with(Use&& use) {
    checked<std::invoke_result_t<Use, T&>>();
    const turn mine(*this);
    return std::invoke(std::forward<Use>(use), value_);
  }
  template <class Use>
  auto with(Use&& use) const {
    checked<std::invoke_result_t<Use, const T&>>();
    const turn mine(*this);
    return std::invoke(std::forward<Use>(use), value_);
  }

private:
  template <class Given>
  static consteval void checked() {
    static_assert(!std::is_reference_v<Given> && !std::is_pointer_v<Given> &&
                      !detail::only_points<Given>,
                  "sync::guarded: with() gives what the function returns after the guard is gone, "
                  "and a reference, a pointer, a string_view or a span would still lead into the "
                  "object. Return a copy, or do the work inside");
    static_assert(!detail::is_task<std::remove_cvref_t<Given>>,
                  "sync::guarded: the function of with() is no coroutine, whose body would run "
                  "without the guard. Take what it needs out of the object first");
  }

  // Of one thread, from its constructor to its end.
  class turn {
  public:
    explicit turn(const guarded& of) noexcept : of_(of) {
      const void* const me = detail::this_thread();
      std::uint32_t seen = free;
      if (!of_.state_.compare_exchange_strong(seen, taken, std::memory_order_acquire,
                                              std::memory_order_relaxed)) {
        // Only this thread writes its own address there, so it reads that alone if it is inside.
        if (of_.inside_.load(std::memory_order_relaxed) == me)
          vtr::panic("sync::guarded: with() inside with() of the same object: this thread would "
                     "wait for itself. Do both in one, or hand the object on");
#if __STDC_HOSTED__
        while (of_.state_.exchange(awaited, std::memory_order_acquire) != free)
          of_.state_.wait(awaited, std::memory_order_relaxed);
#else // no system to sleep in: the other core is out in a moment
        while (of_.state_.exchange(taken, std::memory_order_acquire) != free)
          while (of_.state_.load(std::memory_order_relaxed) != free) {
          }
#endif
      }
      of_.inside_.store(me, std::memory_order_relaxed);
    }
    turn(const turn&) = delete;
    turn& operator=(const turn&) = delete;
    ~turn() {
      of_.inside_.store(nullptr, std::memory_order_relaxed);
#if __STDC_HOSTED__
      if (of_.state_.exchange(free, std::memory_order_release) == awaited)
        of_.state_.notify_one();
#else
      of_.state_.store(free, std::memory_order_release);
#endif
    }

  private:
    const guarded& of_;
  };

  static constexpr std::uint32_t free = 0;
  static constexpr std::uint32_t taken = 1;
  static constexpr std::uint32_t awaited = 2; // taken, and others may sleep

  mutable std::atomic<std::uint32_t> state_{free};
  mutable std::atomic<const void*> inside_{nullptr}; // the thread that is in with()
  T value_;
};

} // namespace vtr::sync
