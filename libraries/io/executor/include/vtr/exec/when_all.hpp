// Several tasks at once that are of use only together: the first failure stops the others.
//
//   const auto [text, image] =
//       co_await exec::when_all([&](auto stop) { return fetch(page, stop); },
//                               [&](auto stop) { return fetch(picture, stop); });
//
// Each call gets a token and returns a task. The await gives what the tasks returned, as
// vtr::when_all does (vtr/coro/when_all.hpp): a std::tuple in the order of the calls, with
// vtr::nothing for a task that returns nothing, or nothing when none of them returns
// anything. When a task throws, the token asks the others to stop; once all have ended, the
// first exception is thrown from the await, and later ones are released unseen (decision
// 0096 item 16). Stopping is a request: a task that ignores its token runs on, and the await
// waits for it.
//
// A "no" that a task returns, false or an error, stops nobody: it is one of the results. With
// the program's own token in front, `when_all(stop, ...)`, the tasks' token follows it, and
// the tasks say in their results what they did not do.
//
// `when_all(source, tasks...)`, for tasks that were made with the token of a source of the
// caller's, is the older form, without results.
//
// Separate header: code that does not join carries none of it; vtr::when_all has no token,
// for code with no I/O.
#pragma once

#include <coroutine>
#include <cstddef>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/join.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/detail/calls.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::exec {

namespace detail {

// Puts what a task returned in its place; its failure stops the others.
template <class T>
struct stopping_sink {
  io::linked_cancel_source* source;
  std::optional<value_or_nothing<T>>* place;
  void operator()(join_state& all, ::vtr::detail::task_promise<T>& left) const noexcept {
    if (left.failure) [[unlikely]] {
      all.keep(left.failure);
      source->source().request_cancel();
    } else if constexpr (std::is_void_v<T>) {
      place->emplace();
    } else {
      place->emplace(left.take());
    }
  }
};
// The same where no task returns anything.
struct stopping_end {
  io::linked_cancel_source* source;
  void operator()(join_state& all, ::vtr::detail::task_promise<void>& left) const noexcept {
    if (left.failure) [[unlikely]] {
      all.keep(left.failure);
      source->source().request_cancel();
    }
  }
};

// What the calls return: awaited once, at once.
template <class... T>
class [[nodiscard]] calls_awaiter {
  static constexpr bool gives = !(std::is_void_v<T> && ...);
  using results_type =
      std::conditional_t<gives, std::tuple<std::optional<value_or_nothing<T>>...>, std::tuple<>>;

public:
  template <class... Front, class... Call>
  calls_awaiter(io::cancel_token stop, const frames_front<Front...>& frames, Call&... call)
      : source_(stop), row_(call_each(
                           std::index_sequence_for<T...>{}, frames, source_.token(),
                           [this]<std::size_t I>(std::integral_constant<std::size_t, I>) {
                             if constexpr (gives)
                               return stopping_sink<std::tuple_element_t<I, std::tuple<T...>>>{
                                   &source_, &std::get<I>(results_)};
                             else
                               return stopping_end{&source_};
                           },
                           call...)) {}
  calls_awaiter(const calls_awaiter&) = delete;
  calls_awaiter& operator=(const calls_awaiter&) = delete;

  bool await_ready() const noexcept { return false; }
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    static_assert(is_async_frame_promise<P>,
                  "exec::when_all is awaited from a coroutine whose promise derives first from "
                  "vtr::async_frame (vtr/coro/async_frame.hpp)");
    return row_.start(parent);
  }
  auto await_resume() {
    row_.rethrow_failure();
    if constexpr (gives)
      return std::apply(
          [](auto&... one) { return std::tuple<value_or_nothing<T>...>(std::move(*one)...); },
          results_);
  }

private:
  io::linked_cancel_source source_;
  [[no_unique_address]] results_type results_;
  join_row<sizeof...(T)> row_; // last: its tasks use both
};

// Requests cancellation when destroyed before its task returned: in the unwinding of a
// throw out of the task.
struct cancel_unless_returned {
  io::cancel_source* src;
  bool returned = false; // set once the task's await returned a value
  explicit cancel_unless_returned(io::cancel_source* source) noexcept : src(source) {}
  cancel_unless_returned(const cancel_unless_returned&) = delete;
  cancel_unless_returned& operator=(const cancel_unless_returned&) = delete;
  ~cancel_unless_returned() {
    if (!returned)
      src->request_cancel();
  }
};
template <class T>
task<void> cancel_on_throw(task<T> t, io::cancel_source* src) {
  cancel_unless_returned guard{src};
  (void)co_await std::move(t);
  guard.returned = true;
}
} // namespace detail

// Await it at once (`co_await exec::when_all(...)`). Each call is called here, once, and not
// kept: it returns a task, and is no coroutine itself. Destroying the coroutine that awaits
// destroys the tasks that have not ended.
// Allocates one frame around each task, beside the task's own, from the default pool or from
// `frames`, and has none of its own.
// Throws: the first exception a task let escape, once all have ended; out_of_space when a
// frame is refused, and what a call throws, and then no task has run.
template <detail::stoppable_call... Call>
  requires(sizeof...(Call) > 0)
auto when_all(Call&&... call) {
  return detail::calls_awaiter<detail::answer_of<Call>...>({}, std::tuple<>{}, call...);
}
// The same, and `stop`, the program's own token, stops the tasks.
template <detail::stoppable_call... Call>
  requires(sizeof...(Call) > 0)
auto when_all(io::cancel_token stop, Call&&... call) {
  return detail::calls_awaiter<detail::answer_of<Call>...>(stop, std::tuple<>{}, call...);
}
// The same, with the frames around the tasks from `frames`, as a coroutine's
// (vtr/coro/frame.hpp).
template <class Frames, detail::stoppable_call... Call>
  requires(sizeof...(Call) > 0)
auto when_all(std::allocator_arg_t, Frames& frames, io::cancel_token stop, Call&&... call) {
  return detail::calls_awaiter<detail::answer_of<Call>...>(
      stop, detail::named_frames<Frames>{std::allocator_arg, frames}, call...);
}

// The older form, an awaitable task: await it at once
// (`co_await exec::when_all(src, f(src.token()), g(src.token()))`). The first task to throw
// requests cancellation on `src`, which must outlive the await.
// Throws: the first exception a task let escape, once all have finished.
template <class... T>
  requires(sizeof...(T) > 0)
task<void> when_all(io::cancel_source& src, VTR_CORO_AWAIT_ELIDABLE_ARGUMENT task<T>... tasks) {
  co_await vtr::when_all(detail::cancel_on_throw(std::move(tasks), &src)...);
}

} // namespace vtr::exec
