// What a call that waits for several tasks is built from: vtr::when_all, and exec::when_all,
// exec::when_any and exec::first_answer. For such calls, not for programs.
//
// Each task gets one frame around it, a joined_task, which starts it, hands what it left to
// a `Sink`, and is gone. A join_row holds the N of them right behind the state they share,
// so a frame carries no links, and the row always holds just those that have not ended:
// destroying it, in the unwinding after a refused frame or with the coroutine that waits,
// destroys those and no others, whether they ever ran or not.
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>

namespace vtr {

// Stands for the result of a task that returns nothing, where one is wanted.
struct nothing {
  bool operator==(const nothing&) const = default;
};
template <class T>
using value_or_nothing = std::conditional_t<std::is_void_v<T>, nothing, T>;

// Shared by a join and its tasks: the join's front (the tasks left and the parent), which a
// walk reaches through a frame's link (async_frame.hpp), then the first failure, which the
// join rethrows when all have ended. It holds at most one of the core's exception slots.
struct join_state : async_join {
  std::exception_ptr failure{};

  // Takes what a task's body let escape, if anything, when it is the first. A later one
  // stays with its task, and is released with it.
  void keep(std::exception_ptr& escaped) noexcept {
    if (escaped) [[unlikely]]
      if (!failure)
        swap(failure, escaped); // the library's own, by argument-dependent lookup
  }
};

// The coroutine around one task, which owns its frame, and the task in it, until the task
// ends: then the frame takes itself out of its row and frees itself. Its promise has no
// async frame header: in the header's continuation place it holds the link to the state, so
// a walk from inside the task goes on through the state to the parent, and a program
// without throw-trace's capture pays nothing for the chain here (decision 0107 item 1).
struct joined_task {
  // The link, and how the frame ends.
  struct promise_type : detail::frame_allocation {
    // The state's address plus async_join_tag; set by the row before the task starts. Made
    // from the row's own address, so that it reaches the row's frames too.
    unsigned char* join = nullptr;
    [[nodiscard]] join_state& state() const noexcept {
      return *reinterpret_cast<join_state*>(join - async_join_tag);
    }
    joined_task get_return_object() noexcept {
      return joined_task(std::coroutine_handle<promise_type>::from_promise(*this));
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    // Out of the row, away, and the last one resumes the parent.
    struct final_awaiter {
      bool await_ready() noexcept { return false; }
      std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> self) noexcept {
        join_state& s = self.promise().state();
        auto* mine = reinterpret_cast<joined_task*>(self.promise().join - async_join_tag +
                                                    sizeof(join_state));
        while (mine->frame != self)
          ++mine;
        mine->frame = nullptr;
        self.destroy();
        if (--s.remaining == 0)
          return s.parent;
        return std::noop_coroutine();
      }
      void await_resume() noexcept {}
    };
    final_awaiter final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    // The body awaits through joined_awaiter, which cannot throw, and no sink throws.
    [[noreturn]] void unhandled_exception() noexcept {
      vtr::panic("exception escaped a joined task's frame");
    }
  };
  explicit joined_task(std::coroutine_handle<promise_type> made) noexcept : frame(made) {}
  joined_task(joined_task&& other) noexcept : frame(std::exchange(other.frame, {})) {}
  joined_task& operator=(joined_task&&) = delete;
  ~joined_task() {
    if (frame)
      frame.destroy();
  }

  std::coroutine_handle<promise_type> frame; // null once the task has ended
};
// The link is where the walk reads a header's continuation (async_frame.hpp).
static_assert(offsetof(joined_task::promise_type, join) == offsetof(async_frame, continuation));
static_assert(sizeof(unsigned char*) == sizeof(std::coroutine_handle<>));
static_assert(alignof(joined_task::promise_type) <= 2 * sizeof(void*));
static_assert(alignof(join_state) > async_join_tag);

namespace detail {
// Runs a task from the frame around it, and gives the state. What the task left stays in its
// promise, a failure included, which is not rethrown: it keeps the record it was given where
// it was thrown.
template <class T>
struct joined_awaiter {
  std::coroutine_handle<task_promise<T>> task_frame; // owned by the coroutine's parameter
  bool await_ready() noexcept { return false; }
  std::coroutine_handle<>
  await_suspend(std::coroutine_handle<joined_task::promise_type> child) noexcept {
    task_frame.promise().continuation = child;
    return task_frame;
  }
  // The frame around the task is its continuation, so the awaiter holds only the task's.
  join_state& await_resume() noexcept {
    return std::coroutine_handle<joined_task::promise_type>::from_address(
               task_frame.promise().continuation.address())
        .promise()
        .state();
  }
};
// The end of a joined task, given the state in one expression: named, it would lie in the
// frame.
template <class T, class Sink>
void hand_over(join_state& state, Sink& sink, task<T>& ended) noexcept {
  sink(state, ended.handle().promise());
}
} // namespace detail

// One task and what becomes of it: `sink(state, promise)` is called when the task has ended,
// with `promise.failure` set or `promise.take()` to be called. It throws nothing.
// Throws: out_of_space when the frame is refused; the task is then destroyed unstarted.
template <class T, class Sink>
joined_task join_one(task<T> work, Sink sink) {
  VTR_ASSERT(work.valid() && !work.done());
  detail::hand_over(co_await detail::joined_awaiter<T>{work.handle()}, sink, work);
}
// The same, its frame from `frames`.
template <class Frames, class T, class Sink>
joined_task join_one(std::allocator_arg_t, Frames& /*frames*/, task<T> work, Sink sink) {
  VTR_ASSERT(work.valid() && !work.done());
  detail::hand_over(co_await detail::joined_awaiter<T>{work.handle()}, sink, work);
}

// N tasks and their state. Awaited through what holds it.
template <std::size_t N>
struct join_row {
  // One count more than tasks while they are started, so that one that ends at once cannot
  // resume the parent while `start` still runs.
  join_state state{{N + 1, {}}, {}};
  // Those that have not ended. Right behind the state, where one that ends finds itself, and
  // destroyed before it, since one that ends meanwhile still counts down. Such a one never
  // resumes the parent: the one being destroyed is never counted.
  std::array<joined_task, N> tasks;

  explicit join_row(std::array<joined_task, N>&& made) noexcept : tasks(std::move(made)) {}
  join_row(const join_row&) = delete;
  join_row& operator=(const join_row&) = delete;

  // Starts them in order. False when all have ended by then: the parent goes on. Otherwise
  // the last to end resumes it.
  bool start(std::coroutine_handle<> parent) noexcept {
    static_assert(N == 0 || sizeof(join_row) == sizeof(join_state) + N * sizeof(joined_task),
                  "nothing lies between the state and the tasks, or behind them");
    state.parent = parent;
    for (joined_task& t : tasks)
      t.frame.promise().join = reinterpret_cast<unsigned char*>(this) + async_join_tag;
    for (joined_task& t : tasks)
      t.frame.resume();
    return --state.remaining != 0;
  }
  // Throws: the first failure that was kept, if any.
  void rethrow_failure() {
    if (state.failure) [[unlikely]]
      detail::rethrow_kept(state.failure);
  }
};

} // namespace vtr
