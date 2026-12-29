// Runs so many tasks at once as a program finds out while it runs, and gives what they
// returned, in their order:
//
//   std::vector<vtr::task<int>> asks;
//   for (const int id : ids)
//     asks.push_back(price(shop, id));
//   const std::vector<int> cents = co_await vtr::when_all(std::move(asks));
//
// The results lie where the tasks did: they come in a vector with the same allocator. When
// the tasks return nothing, the await gives nothing either. Without a task it goes on at
// once. For a number that is known when the program is written: vtr/coro/when_all.hpp.
//
// Where there is no std::vector, in an image, a std::span of tasks that return nothing:
// each writes what it found where its caller wants it.
//
//   co_await vtr::when_all(std::span(asks)); // the tasks are gone then, the places empty
//
// The tasks run inline until they suspend, and whoever resumes the last one to finish
// resumes the parent. All of them are started: a program that must not ask for all at once
// hands them over in parts.
//
// A task that throws: as in when_all.hpp. The first exception is kept and rethrown from the
// await when all have finished, and later ones are released unseen; the other tasks run on,
// and what they returned is gone.
//
// Allocates one frame for each task, beside the task's own: from the default pool, or, with
// `when_all(std::allocator_arg, frames, ...)`, from `frames`. The tasks' own frames, and
// with them what they returned, stay until all have finished.
#pragma once

#include <coroutine>
#include <cstddef>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/join.hpp>
#include <vtr/coro/task.hpp>
#if __STDC_HOSTED__
#include <vector> // and std::allocator_traits, which every container's header has
#endif

namespace vtr {

namespace detail {

// The coroutine that a task of a row goes on in when it ends: it keeps the failure and
// counts, and the last one resumes the parent. The task's continuation is all that refers to
// it, so nobody searches for it. A walk from inside the task goes through it to the parent,
// as through a joined_task: its promise has the link in the same place.
struct ended_note {
  struct promise_type : frame_allocation {
    unsigned char* join = nullptr; // the join's address plus async_join_tag
    ended_note get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    [[noreturn]] void unhandled_exception() noexcept { vtr::panic("a note threw"); }
  };
  std::coroutine_handle<promise_type> frame;
};
static_assert(offsetof(ended_note::promise_type, join) == offsetof(async_frame, continuation));
static_assert(alignof(ended_note::promise_type) <= 2 * sizeof(void*));

// Takes note of the end of the task that has this promise. Nothing resumes it after that.
struct note_and_go {
  task_promise_base* ended;
  bool await_ready() noexcept { return false; }
  std::coroutine_handle<>
  await_suspend(std::coroutine_handle<ended_note::promise_type> self) noexcept {
    auto& all = *reinterpret_cast<join_state*>(self.promise().join - async_join_tag);
    all.keep(ended->failure);
    return --all.remaining == 0 ? all.parent : std::noop_coroutine();
  }
  void await_resume() noexcept {}
};
inline ended_note note_end(task_promise_base* of) { co_await note_and_go{of}; }
template <class Frames>
ended_note note_end(std::allocator_arg_t, Frames& /*frames*/, task_promise_base* of) {
  co_await note_and_go{of};
}

// Tasks in a row that somebody else has the room for, and who waits for them.
template <class T>
class [[nodiscard("co_await it: no task has run")]] when_all_row {
public:
  // `front` is std::allocator_arg and the memory, or nothing.
  template <class... Front>
  explicit when_all_row(std::span<task<T>> given, Front&... front) : tasks_(given) {
    for (const task<T>& each : tasks_)
      if (!each.valid() || each.done())
        vtr::panic("when_all: a task in the row is empty, or has run already");
    // A frame that is refused leaves the tasks as they came.
    struct undo {
      std::span<task<T>> made;
      ~undo() {
        for (task<T>& each : made)
          std::exchange(each.handle().promise().continuation, {}).destroy();
      }
    } noted{};
    for (std::size_t i = 0; i < tasks_.size(); ++i) {
      auto& promise = tasks_[i].handle().promise();
      promise.continuation = note_end(front..., &promise).frame;
      noted.made = tasks_.first(i + 1);
    }
    noted.made = {};
  }
  when_all_row(const when_all_row&) = delete;
  when_all_row& operator=(const when_all_row&) = delete;
  // The last task goes first, and its note after it. One that another ends on its way out
  // still counts, but never resumes the parent: the one being destroyed is never counted.
  ~when_all_row() {
    for (std::size_t i = tasks_.size(); i-- > 0;) {
      const std::coroutine_handle<> note = tasks_[i].handle().promise().continuation;
      tasks_[i] = {};
      note.destroy();
    }
  }

  bool await_ready() noexcept { return tasks_.empty(); }
  // False when all have ended by the time all are started: the parent goes on.
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    static_assert(is_async_frame_promise<P>,
                  "vtr::when_all is awaited from a coroutine whose promise derives first "
                  "from vtr::async_frame (vtr/coro/async_frame.hpp)");
    return start(parent);
  }
  void await_resume() {
    if (state_.failure) [[unlikely]]
      rethrow_kept(state_.failure);
  }

private:
  bool start(std::coroutine_handle<> parent) noexcept {
    // One more than tasks, so that one that ends at once cannot resume the parent while the
    // others are still to be started.
    state_.remaining = tasks_.size() + 1;
    state_.parent = parent;
    for (task<T>& each : tasks_)
      std::coroutine_handle<ended_note::promise_type>::from_address(
          each.handle().promise().continuation.address())
          .promise()
          .join = reinterpret_cast<unsigned char*>(&state_) + async_join_tag;
    for (task<T>& each : tasks_)
      each.handle().resume();
    return --state_.remaining != 0;
  }

  join_state state_{{0, {}}, {}};
  std::span<task<T>> tasks_;
};

} // namespace detail

// Await it at once. It takes the tasks out of the span, whose room has to outlive the wait:
// destroying the coroutine that awaits destroys those that have not ended, the last one
// first.
// Throws: the first exception a task let escape, once all have finished; out_of_space when a
// frame around a task is refused: then no task has run, and all are still in the span.
template <std::size_t N>
detail::when_all_row<void> when_all(std::span<task<void>, N> tasks) {
  return detail::when_all_row<void>(tasks);
}
// The same, with the frames around the tasks from `frames`, as a coroutine's (frame.hpp).
template <class Frames, std::size_t N>
detail::when_all_row<void> when_all(std::allocator_arg_t given, Frames& frames,
                                    std::span<task<void>, N> tasks) {
  return detail::when_all_row<void>(tasks, given, frames);
}

#if __STDC_HOSTED__
namespace detail {
// A row that owns its tasks, and gives their results.
template <class T, class A>
class [[nodiscard("co_await it: no task has run")]] when_all_vector {
  using results_type = std::vector<T, typename std::allocator_traits<A>::template rebind_alloc<T>>;

public:
  template <class... Front>
  explicit when_all_vector(std::vector<task<T>, A>&& given, Front&... front)
      : tasks_(std::move(given)), results_(room_for(tasks_)), row_(tasks_, front...) {}

  bool await_ready() noexcept { return row_.await_ready(); }
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    return row_.await_suspend(parent);
  }
  results_type await_resume() {
    row_.await_resume();
    for (task<T>& each : tasks_)
      results_.push_back(each.handle().promise().take());
    return std::move(results_);
  }

private:
  // Made before any task has run, so that no result is lost for want of memory.
  static results_type room_for(const std::vector<task<T>, A>& tasks) {
    results_type out(typename results_type::allocator_type(tasks.get_allocator()));
    out.reserve(tasks.size());
    return out;
  }

  std::vector<task<T>, A> tasks_;
  results_type results_;
  when_all_row<T> row_; // last: it goes first, with the tasks
};
template <class A>
class [[nodiscard("co_await it: no task has run")]] when_all_vector<void, A> {
public:
  template <class... Front>
  explicit when_all_vector(std::vector<task<void>, A>&& given, Front&... front)
      : tasks_(std::move(given)), row_(tasks_, front...) {}

  bool await_ready() noexcept { return row_.await_ready(); }
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    return row_.await_suspend(parent);
  }
  void await_resume() { row_.await_resume(); }

private:
  std::vector<task<void>, A> tasks_;
  when_all_row<void> row_; // last: it goes first, with the tasks
};
} // namespace detail

// The same with the tasks given away, and with what each returned, in their order.
// Throws: as with a span, and what the vector's allocator throws when the results find no
// room: then no task has run either. In both cases all of them are gone.
template <class T, class A>
detail::when_all_vector<T, A> when_all(std::vector<task<T>, A> tasks) {
  return detail::when_all_vector<T, A>(std::move(tasks));
}
template <class Frames, class T, class A>
detail::when_all_vector<T, A> when_all(std::allocator_arg_t given, Frames& frames,
                                       std::vector<task<T>, A> tasks) {
  return detail::when_all_vector<T, A>(std::move(tasks), given, frames);
}
#endif

} // namespace vtr
