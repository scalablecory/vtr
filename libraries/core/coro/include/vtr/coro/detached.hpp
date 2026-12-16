// Starting a task with no awaiting parent. The starter frame owns the task and destroys
// itself when the task completes, then calls an optional completion hook. Used by
// executors and by tests that drive tasks without an executor.
//
// A detached task has no awaiter to rethrow to (decision 0096 item 6): an exception that
// leaves it goes to the hook's `on_failure` when it has one (a task_scope keeps the first
// for its join), and otherwise panics with the task's name and the exception's type:
// "exception escaped the detached task NAME (TYPE)". The starter awaits the task without
// rethrowing, so its own frame, the hook calls and the executor loop above it stay
// `noexcept`.
#pragma once

#include <coroutine>
#include <cstddef>
#include <exception>
#include <typeinfo>
#include <vtr/coro/task.hpp>

namespace vtr {

// Called when a detached task finishes. Intrusive, so starting needs no allocation beyond
// the starter frame itself.
// The hook must outlive the task.
struct detached_hook {
  // Called once, from the starter's frame after the task finished and just before that
  // frame frees itself; null calls nothing.
  void (*on_done)(detached_hook* self) noexcept = nullptr;
  // Called before on_done when the task ended with an exception, with that exception;
  // null panics instead (the header comment). Runs in no handler, so it may rethrow
  // nothing: it keeps or drops the exception, on the starting core.
  void (*on_failure)(detached_hook* self, std::exception_ptr failure) noexcept = nullptr;
};

namespace detail {

// Panics for an exception that left a detached task with no hook to take it.
[[noreturn, gnu::cold, gnu::noinline]] inline void
escaped_detached(const char* name, const std::exception_ptr& failure) noexcept {
  char message[160];
  std::size_t at = 0;
  const auto append = [&](const char* text) noexcept {
    while (*text != '\0' && at + 1 < sizeof(message))
      message[at++] = *text++;
  };
  append("exception escaped the detached task ");
  append(name != nullptr ? name : "(unnamed)");
  if (const std::type_info* type = failure.__cxa_exception_type()) {
    append(" (");
    append(type->name());
    append(")");
  }
  message[at] = '\0';
  vtr::panic(message);
}

// Awaits a task like task::awaiter but leaves what its body let escape in the promise,
// for the starter to hand on: no rethrow, so the starter's body cannot throw.
template <class T>
struct settle_awaiter {
  std::coroutine_handle<task_promise<T>> task_frame; // the awaited task's
  bool await_ready() noexcept { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
    task_frame.promise().continuation = caller;
    return task_frame;
  }
  void await_resume() noexcept {}
};

struct detached_starter {
  // Its header ends a chain: nothing awaits a starter (the continuation stays the no-op
  // coroutine, the failure unused).
  struct promise_type : async_frame, frame_allocation {
    detached_starter get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    // The body awaits through settle_awaiter and calls only noexcept hooks.
    [[noreturn]] void unhandled_exception() noexcept {
      vtr::panic("exception escaped a detached task's starter");
    }
  };
  std::coroutine_handle<promise_type> h;
};

inline detached_starter run_detached(task<void> t, detached_hook* hook, const char* name) {
  VTR_ASSERT(t.valid() && !t.done());
  co_await settle_awaiter<void>{t.handle()};
  if (std::exception_ptr failure = std::exchange(t.handle().promise().failure, nullptr)) {
    if (hook == nullptr || hook->on_failure == nullptr)
      escaped_detached(name, failure);
    hook->on_failure(hook, std::move(failure));
  }
  if (hook && hook->on_done)
    hook->on_done(hook);
}
} // namespace detail

// Returns the starter's handle without running it; resume it (or post it to an executor)
// to start the task. The starter frees itself when the task completes. `name` (a string
// that outlives the task, or null) names the task in the panic for an exception nothing
// takes (the header comment).
inline std::coroutine_handle<> make_detached(task<void> t, detached_hook* hook = nullptr,
                                             const char* name = nullptr) noexcept {
  return detail::run_detached(std::move(t), hook, name).h;
}

// Starts the task now; it runs until its first suspension.
inline void start_detached(task<void> t, detached_hook* hook = nullptr,
                           const char* name = nullptr) noexcept {
  make_detached(std::move(t), hook, name).resume();
}

} // namespace vtr
