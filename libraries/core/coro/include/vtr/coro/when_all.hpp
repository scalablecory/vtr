// Runs several tasks at once and gives what they returned, in their order:
//
//   const auto [cents, stock] = co_await vtr::when_all(price(shop), in_stock(shop));
//
// The result is a std::tuple, with vtr::nothing for a task that returns nothing, so that
// names and tasks stay in step. When none of them returns anything, the await gives nothing
// either.
//
// It needs no scheduler: the tasks run inline until they suspend, and whoever resumes the
// last one to finish resumes the parent. Separate header so code that does not use it
// carries none of it.
//
// A task that throws (decision 0096 item 16): when_all keeps the first exception, still waits for
// every task to finish, then rethrows it from the await; later exceptions are released unseen, so
// it holds at most one exception. It owns no cancellation source, so the other tasks run on.
// exec::when_all (vtr/exec/when_all.hpp) hands them a token and stops them.
//
// Each task is one that has not been started: one that waits for something already would be
// resumed as if that had come. What when_all returns is awaited once, as a task is. Nothing
// checks either.
//
// Allocates one frame for each task, beside the task's own: from the default pool, or, with
// `when_all(std::allocator_arg, frames, ...)`, from `frames`. The tasks' own frames Clang
// puts into the awaiting one, when the first form is awaited with calls in it.
#pragma once

#include <coroutine>
#include <cstddef>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/coro/join.hpp>
#include <vtr/coro/task.hpp>

namespace vtr {

namespace detail {
template <class T>
void keep_failure(join_state& state, task<T>& ended) noexcept {
  state.keep(ended.handle().promise().failure);
}
// The frame around a task that returns nothing.
template <class T>
joined_task when_all_run(task<T> t) {
  VTR_ASSERT(t.valid() && !t.done());
  keep_failure(co_await joined_awaiter<T>{t.handle()}, t);
}
template <class Frames, class T>
joined_task when_all_run(std::allocator_arg_t, Frames& /*frames*/, task<T> t) {
  VTR_ASSERT(t.valid() && !t.done());
  keep_failure(co_await joined_awaiter<T>{t.handle()}, t);
}

template <std::size_t N>
struct VTR_CORO_AWAIT_ELIDABLE when_all_awaiter {
  join_row<N> row;

  when_all_awaiter(std::array<joined_task, N> tasks) noexcept : row(std::move(tasks)) {}
  when_all_awaiter(const when_all_awaiter&) = delete;
  when_all_awaiter& operator=(const when_all_awaiter&) = delete;
  bool await_ready() noexcept { return N == 0; }
  // The parent's promise starts with an async frame, as a task's awaiter requires. Always
  // inline, as task's: the check is compile-time only.
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    static_assert(is_async_frame_promise<P>,
                  "vtr::when_all is awaited from a coroutine whose promise derives first "
                  "from vtr::async_frame (vtr/coro/async_frame.hpp)");
    return row.start(parent);
  }
  // From an awaiter that wraps this one and passes the parent on type-erased: not
  // checked, as task's awaiter.
  bool await_suspend(std::coroutine_handle<> parent) noexcept { return row.start(parent); }
  void await_resume() { row.rethrow_failure(); }
};

// Puts what a task returned in its place, or keeps its failure.
template <class T>
struct result_sink {
  std::optional<value_or_nothing<T>>* place;
  void operator()(join_state& all, task_promise<T>& left) const noexcept {
    if (left.failure) [[unlikely]] {
      all.keep(left.failure);
    } else if constexpr (std::is_void_v<T>) {
      place->emplace();
    } else {
      place->emplace(left.take());
    }
  }
};

template <class... T>
struct VTR_CORO_AWAIT_ELIDABLE when_all_results {
  std::tuple<std::optional<value_or_nothing<T>>...> results;
  join_row<sizeof...(T)> row; // last: its tasks write into the results

  // `front` is std::allocator_arg and the memory, or nothing.
  template <std::size_t... I, class... Front>
  when_all_results(std::index_sequence<I...>, std::tuple<Front&...> front, task<T>&... tasks)
      : row(std::apply(
            [&](Front&... f) {
              return std::array<joined_task, sizeof...(T)>{
                  join_one(f..., std::move(tasks), result_sink<T>{&std::get<I>(results)})...};
            },
            front)) {}
  when_all_results(const when_all_results&) = delete;
  when_all_results& operator=(const when_all_results&) = delete;
  bool await_ready() noexcept { return false; }
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    static_assert(is_async_frame_promise<P>,
                  "vtr::when_all is awaited from a coroutine whose promise derives first "
                  "from vtr::async_frame (vtr/coro/async_frame.hpp)");
    return row.start(parent);
  }
  std::tuple<value_or_nothing<T>...> await_resume() {
    row.rethrow_failure();
    return std::apply(
        [](auto&... r) { return std::tuple<value_or_nothing<T>...>(std::move(*r)...); }, results);
  }
};
} // namespace detail

// Await it at once (`co_await when_all(f(), g())`). Destroying the coroutine that awaits it
// destroys the tasks that have not ended, the last one first, as destroying a coroutine
// that awaits one task does; none of them may do it, since it would destroy itself while
// it runs. Never awaited, it frees the tasks unstarted.
// Throws: the first exception a task let escape, once all have finished; out_of_space when a
// frame around a task is refused, and then no task has run.
template <class... T>
  requires(std::is_void_v<T> && ...)
detail::when_all_awaiter<sizeof...(T)> when_all(VTR_CORO_AWAIT_ELIDABLE_ARGUMENT task<T>... tasks) {
  return {{detail::when_all_run(std::move(tasks))...}};
}
template <class... T>
  requires(!(std::is_void_v<T> && ...))
detail::when_all_results<T...> when_all(VTR_CORO_AWAIT_ELIDABLE_ARGUMENT task<T>... tasks) {
  return {std::index_sequence_for<T...>{}, std::tuple<>{}, tasks...};
}
// The same, with the frames around the tasks from `frames`, as a coroutine's (frame.hpp).
template <class Frames, class... T>
  requires(std::is_void_v<T> && ...)
detail::when_all_awaiter<sizeof...(T)> when_all(std::allocator_arg_t, Frames& frames,
                                                task<T>... tasks) {
  return {{detail::when_all_run(std::allocator_arg, frames, std::move(tasks))...}};
}
template <class Frames, class... T>
  requires(!(std::is_void_v<T> && ...))
detail::when_all_results<T...> when_all(std::allocator_arg_t, Frames& frames, task<T>... tasks) {
  return {std::index_sequence_for<T...>{},
          std::tuple<const std::allocator_arg_t&, Frames&>{std::allocator_arg, frames}, tasks...};
}

} // namespace vtr
