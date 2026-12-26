// Starts a task that nobody waits for (decision 0252 item 13):
//
//   vtr::start(show_page(loop), [](const std::exception& e) { complain(e.what()); });
//
// The task runs at once, until its first suspension, owns itself from then on and is gone
// when it has ended. What it throws goes to the handler, which takes a `const std::exception&`
// or a `std::exception_ptr`. Without a handler, and for an exception that is no
// std::exception where the handler wants one, the program ends with a panic that names the
// exception's type. A handler that throws ends the program too.
//
// `start(std::allocator_arg, frames, task, handler)` takes the one frame around the task from
// `frames` instead of the default pool. The handler lies in that frame. `start(shop,
// shop.order(), handler)` takes it from where the member coroutines of `shop` have theirs: its
// `coroutine_frame_allocator()` (frame.hpp). `shop` must outlive the task.
//
// Throws: `out_of_space` when that frame is refused; the task never ran, and is gone. It is
// what the call that makes the task throws, so one `catch` hears of both.
//
// In a program with an executor, exec::run starts the first task and exec::with_scope the
// others, and both hand on what a task throws. This is for the place where coroutines meet
// something else: an event loop of your own, or a callback.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>

namespace vtr {

// Hears of what a started task threw.
template <class Handler>
concept failure_handler =
    std::invocable<Handler&, const std::exception&> || std::invocable<Handler&, std::exception_ptr>;

namespace detail {

// The frame around a started task, which owns it. Its promise begins with the task's frame,
// as detached_starter's does and for the same reason: a walk along the awaiting frames
// (async_frame.hpp) ends here, and a program pays nothing for that.
struct started_task {
  struct promise_type : frame_allocation {
    std::coroutine_handle<task_promise<void>> task_frame; // set by start_task; owned
    promise_type() noexcept {} // NOLINT(*-member-init): start_task sets task_frame
    promise_type(const promise_type&) = delete;
    promise_type& operator=(const promise_type&) = delete;
    ~promise_type() { task_frame.destroy(); }
    started_task get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    [[noreturn]] void unhandled_exception() noexcept {
      vtr::panic("exception escaped the handler of a started task");
    }
  };
  std::coroutine_handle<promise_type> frame;
};
static_assert(offsetof(started_task::promise_type, task_frame) ==
              offsetof(async_frame, continuation));

// The await of the task from the frame around it, which gives the task's frame back, with
// what its body let escape still in the promise.
struct started_awaiter {
  std::coroutine_handle<task_promise<void>> task_frame; // set at the suspension
  bool await_ready() noexcept { return false; }
  std::coroutine_handle<>
  await_suspend(std::coroutine_handle<started_task::promise_type> around) noexcept {
    task_frame = around.promise().task_frame;
    task_frame.promise().continuation = around;
    return task_frame;
  }
  std::coroutine_handle<task_promise<void>> await_resume() noexcept { return task_frame; }
};

// A handler that wants the exception itself gets it thrown again, outside the coroutine
// (decision 0210 item 9).
template <class Handler>
[[gnu::cold, gnu::noinline]] void tell(Handler& on_failure, std::exception_ptr failure) noexcept {
  if constexpr (std::invocable<Handler&, const std::exception&>) {
    try {
      std::rethrow_exception(failure);
    } catch (const std::exception& e) {
      on_failure(e);
    } catch (...) {
      escaped_detached(nullptr, failure);
    }
  } else {
    on_failure(std::move(failure)); // NOLINT(performance-move-const-arg): see detached.hpp
  }
}
struct no_handler {
  [[noreturn]] void operator()(const std::exception_ptr& failure) const noexcept {
    escaped_detached(nullptr, failure);
  }
};

template <class Handler>
void settle(std::coroutine_handle<task_promise<void>> ended, Handler& on_failure) noexcept {
  if (ended.promise().failure) [[unlikely]]
    tell(on_failure, std::exchange(ended.promise().failure, nullptr));
}
template <class Handler>
started_task run_started(Handler on_failure) {
  settle(co_await started_awaiter{}, on_failure);
}
template <class Frames, class Handler>
started_task run_started(std::allocator_arg_t, Frames& /*frames*/, Handler on_failure) {
  settle(co_await started_awaiter{}, on_failure);
}
inline void start_task(started_task around, task<void>&& work) noexcept {
  around.frame.promise().task_frame = work.release();
  around.frame.resume();
}

} // namespace detail

// The header comment.
template <failure_handler Handler>
void start(task<void> work, Handler on_failure) {
  VTR_ASSERT(work.valid() && !work.done());
  detail::start_task(detail::run_started(std::move(on_failure)), std::move(work));
}
inline void start(task<void> work) { start(std::move(work), detail::no_handler{}); }

template <class Frames, failure_handler Handler>
void start(std::allocator_arg_t, Frames& frames, task<void> work, Handler on_failure) {
  VTR_ASSERT(work.valid() && !work.done());
  detail::start_task(detail::run_started(std::allocator_arg, frames, std::move(on_failure)),
                     std::move(work));
}
template <class Frames>
void start(std::allocator_arg_t, Frames& frames, task<void> work) {
  start(std::allocator_arg, frames, std::move(work), detail::no_handler{});
}

template <frame_allocator_owner Owner, failure_handler Handler>
void start(Owner& owner, task<void> work, Handler on_failure) {
  auto&& frames = owner.coroutine_frame_allocator(); // a stateless one may be a value
  start(std::allocator_arg, frames, std::move(work), std::move(on_failure));
}
template <frame_allocator_owner Owner>
void start(Owner& owner, task<void> work) {
  start(owner, std::move(work), detail::no_handler{});
}

} // namespace vtr
