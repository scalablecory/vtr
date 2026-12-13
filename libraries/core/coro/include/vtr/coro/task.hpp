// Lazy, move-only coroutine task (decision 0013). A task does nothing until awaited;
// awaiting transfers control symmetrically and resumes the awaiter when the task finishes.
// No scheduler is involved: who resumes a suspended task is decided by whatever it awaits.
//
// Contract:
//  - A task is awaited at most once, as an rvalue (`co_await std::move(t)` or
//    `co_await f()`), while it holds a frame that has not finished (asserted).
//  - The task object owns the frame, before, during and after the await: the frame is freed
//    when the task is destroyed or assigned over, not when the coroutine finishes. Its
//    result is read once by the await.
//  - Destroying a task frees its frame whatever its state. Destroying one suspended inside
//    an operation abandons that operation; the operation, not the frame, owns its buffer
//    until terminal completion (async-io).
//  - An exception escaping the coroutine body panics.
// Frames come from the allocation chosen in `vtr/coro/frame.hpp`.
#pragma once

#include <coroutine>
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/coro/frame.hpp>

namespace vtr {

template <class T = void>
class task;

namespace detail {

// The promise part shared by every task: lazy start, and symmetric transfer back to the
// awaiter at the end.
struct task_promise_base : frame_allocation {
  // Resumed when the body finishes: the awaiting coroutine, set by task::awaiter; a no-op
  // coroutine for a task started by a runner that does not await it.
  std::coroutine_handle<> continuation = std::noop_coroutine();

  std::suspend_always initial_suspend() noexcept { return {}; }
  struct final_awaiter {
    bool await_ready() noexcept { return false; }
    template <class P>
    std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept {
      return h.promise().continuation;
    }
    void await_resume() noexcept {}
  };
  final_awaiter final_suspend() noexcept { return {}; }
  [[noreturn]] void unhandled_exception() noexcept { vtr::panic("exception escaped a task"); }
};

// Holds the co_return value of a task<T> until the awaiter takes it.
template <class T>
struct task_promise : task_promise_base {
  task_promise() noexcept {}
  ~task_promise() {
    if (has_value)
      value.~T();
  }
  task<T> get_return_object() noexcept;
  template <class U>
    requires std::is_constructible_v<T, U&&>
  void return_value(U&& v) noexcept(std::is_nothrow_constructible_v<T, U&&>) {
    ::new (static_cast<void*>(&value)) T(std::forward<U>(v));
    has_value = true;
  }
  // Moves the result out; the body must have returned a value (asserted).
  T take() noexcept {
    VTR_ASSERT(has_value);
    return std::move(value);
  }
  union {
    T value; // constructed by return_value, destroyed with the promise
  };
  bool has_value = false; // whether `value` is constructed
};

template <>
struct task_promise<void> : task_promise_base {
  task<void> get_return_object() noexcept;
  void return_void() noexcept {}
  void take() noexcept {}
};

} // namespace detail

// A lazy coroutine producing a T; the contract is at the top of this file.
template <class T>
class [[nodiscard]] task {
public:
  using promise_type = detail::task_promise<T>;
  using handle_type = std::coroutine_handle<promise_type>;
  using value_type = T;

  task() noexcept = default;
  explicit task(handle_type h) noexcept : h_(h) {}
  task(task&& o) noexcept : h_(std::exchange(o.h_, {})) {}
  task& operator=(task&& o) noexcept {
    if (this != &o) {
      destroy();
      h_ = std::exchange(o.h_, {});
    }
    return *this;
  }
  ~task() { destroy(); }

  [[nodiscard]] bool valid() const noexcept { return static_cast<bool>(h_); } // holds a frame
  [[nodiscard]] bool done() const noexcept { return h_ && h_.done(); }        // the body finished

  // Starts (or resumes) the task by symmetric transfer and returns its result when it
  // finishes; the awaiting coroutine is resumed from the task's final suspend.
  struct awaiter {
    handle_type h;
    bool await_ready() noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
      h.promise().continuation = caller;
      return h;
    }
    T await_resume() noexcept { return h.promise().take(); }
  };
  // Rvalue only, once: the task must hold an unfinished frame (asserted). The task keeps
  // owning the frame after the await.
  awaiter operator co_await() && noexcept {
    VTR_ASSERT(h_ && !h_.done());
    return awaiter{h_};
  }

  // For runners (executor, detached starters): give up ownership of the frame; the caller
  // then destroys it.
  handle_type release() noexcept { return std::exchange(h_, {}); }
  // The frame, still owned by the task (null when it holds none).
  handle_type handle() const noexcept { return h_; }

private:
  void destroy() noexcept {
    if (h_)
      h_.destroy();
    h_ = {};
  }
  handle_type h_{}; // the owned frame; null when empty, moved from or released
};

namespace detail {
template <class T>
task<T> task_promise<T>::get_return_object() noexcept {
  return task<T>{std::coroutine_handle<task_promise<T>>::from_promise(*this)};
}
inline task<void> task_promise<void>::get_return_object() noexcept {
  return task<void>{std::coroutine_handle<task_promise<void>>::from_promise(*this)};
}
} // namespace detail

} // namespace vtr
