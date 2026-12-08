// Lazy, move-only coroutine task (decision 0013). A task does nothing until awaited;
// awaiting transfers control symmetrically and resumes the awaiter when the task finishes.
// No scheduler is involved: who resumes a suspended task is decided by whatever it awaits.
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

struct task_promise_base : frame_allocation {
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
  T take() noexcept {
    VTR_ASSERT(has_value);
    return std::move(value);
  }
  union {
    T value;
  };
  bool has_value = false;
};

template <>
struct task_promise<void> : task_promise_base {
  task<void> get_return_object() noexcept;
  void return_void() noexcept {}
  void take() noexcept {}
};

} // namespace detail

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

  [[nodiscard]] bool valid() const noexcept { return static_cast<bool>(h_); }
  [[nodiscard]] bool done() const noexcept { return h_ && h_.done(); }

  struct awaiter {
    handle_type h;
    bool await_ready() noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
      h.promise().continuation = caller;
      return h;
    }
    T await_resume() noexcept { return h.promise().take(); }
  };
  awaiter operator co_await() && noexcept {
    VTR_ASSERT(h_ && !h_.done());
    return awaiter{h_};
  }

  // For runners (executor, detached starters): give up ownership of the frame.
  handle_type release() noexcept { return std::exchange(h_, {}); }
  handle_type handle() const noexcept { return h_; }

private:
  void destroy() noexcept {
    if (h_)
      h_.destroy();
    h_ = {};
  }
  handle_type h_{};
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
