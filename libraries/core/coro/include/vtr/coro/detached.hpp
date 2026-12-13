// Starting a task with no awaiting parent. The starter frame owns the task and destroys
// itself when the task completes, then calls an optional completion hook. Used by
// executors and by tests that drive tasks without an executor.
#pragma once

#include <coroutine>
#include <vtr/coro/task.hpp>

namespace vtr {

// Called when a detached task finishes. Intrusive, so starting needs no allocation beyond
// the starter frame itself.
// The hook must outlive the task.
struct detached_hook {
  // Called once, from the starter's frame after the task finished and just before that
  // frame frees itself; null calls nothing.
  void (*on_done)(detached_hook* self) noexcept = nullptr;
};

namespace detail {
struct detached_starter {
  struct promise_type : frame_allocation {
    detached_starter get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    [[noreturn]] void unhandled_exception() noexcept { vtr::panic("exception escaped a task"); }
  };
  std::coroutine_handle<promise_type> h;
};

inline detached_starter run_detached(task<void> t, detached_hook* hook) {
  co_await std::move(t);
  if (hook && hook->on_done)
    hook->on_done(hook);
}
} // namespace detail

// Returns the starter's handle without running it; resume it (or post it to an executor)
// to start the task. The starter frees itself when the task completes.
inline std::coroutine_handle<> make_detached(task<void> t, detached_hook* hook = nullptr) {
  return detail::run_detached(std::move(t), hook).h;
}

// Starts the task now; it runs until its first suspension.
inline void start_detached(task<void> t, detached_hook* hook = nullptr) {
  make_detached(std::move(t), hook).resume();
}

} // namespace vtr
