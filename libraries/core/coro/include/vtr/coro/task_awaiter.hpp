// A task as an awaiter: for a class whose operations are coroutines but have to be awaiters
// themselves, as async-io's concepts ask of a device's or stream's operations (a task has an
// operator co_await instead). Its own header, so that code without it carries none of it.
//
//   task_awaiter<completion> read_blocks(...) { return task_awaiter<completion>(read(...)); }
//
// The task starts when the awaiter is awaited, once; destroying it does what destroying the
// task does (task.hpp). An optimizing Clang does not elide the task's frame into the awaiting
// coroutine's as it may for `co_await read(...)`.
#pragma once

#include <coroutine>
#include <utility>
#include <vtr/coro/task.hpp>

namespace vtr {

// Owns the task and awaits it. A moved-from one is only destroyed or assigned to.
template <class T>
class [[nodiscard]] task_awaiter {
public:
  // `body` holds a frame not yet started (asserted, as for `co_await body`).
  explicit task_awaiter(task<T> body) noexcept
      : body_(std::move(body)), awaiter_(std::move(body_).operator co_await()) {}

  bool await_ready() noexcept { return awaiter_.await_ready(); }
  template <class P>
  [[gnu::always_inline]] std::coroutine_handle<>
  await_suspend(std::coroutine_handle<P> caller) noexcept {
    return awaiter_.await_suspend(caller);
  }
  // Throws: what the task's body let escape.
  T await_resume() { return awaiter_.await_resume(); }

private:
  task<T> body_;                      // owns the frame, which a move leaves where it is
  typename task<T>::awaiter awaiter_; // refers to that frame
};

} // namespace vtr
