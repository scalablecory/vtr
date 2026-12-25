// Runs child tasks concurrently and resumes the parent when all have finished. Needs no
// scheduler: children run inline until they suspend, and whoever resumes the last child
// to finish resumes the parent. Results are discarded; children report through their own
// outputs. Separate header so code that does not use it carries none of it.
//
// A child that throws (decision 0096 item 16): when_all keeps the first exception, still
// waits for every child to finish, then rethrows it from the await; later exceptions are
// released unseen, so it holds at most one of the core's exception slots. It owns no
// cancellation source, so the other children run on: give them a token from a source
// the caller cancels, or use exec::task_scope, which cancels them.
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <utility>
#include <vtr/coro/task.hpp>

namespace vtr {

namespace detail {
// Shared by a when_all awaiter and its children: the join's front (the children left and
// the parent), which a walk reaches through a child's link (async_frame.hpp), then the
// first child's exception, rethrown by the awaiter.
struct when_all_state : async_join {
  std::exception_ptr failure{};
};

// The coroutine that runs one child task. Its promise has no async frame header: in the
// header's continuation place it holds the link to the state (the state's address plus
// async_join_tag), so a walk from inside the task goes on through the state to the
// parent, and a program without throw-trace's capture pays nothing for the chain here
// (decision 0107 item 1). The task's failure moves to the state without a rethrow, so the
// body cannot throw and no handler stores an exception.
// A when_all_child owns its frame, and the task in it, until the task ends: then the frame
// frees itself, and first takes itself out of the awaiter, whose children lie right behind
// the state (when_all_awaiter). So the awaiter always holds the children that have not
// ended, and destroying it, in the unwinding after a refused frame or with the coroutine
// that awaits it, destroys those and no others.
struct when_all_child {
  struct promise_type : frame_allocation {
    // The state's address plus async_join_tag; set by the awaiter before the child starts.
    // Made from the awaiter's own address, so that it reaches the children too.
    unsigned char* join = nullptr;
    when_all_state& state() const noexcept {
      return *reinterpret_cast<when_all_state*>(join - async_join_tag);
    }
    when_all_child get_return_object() noexcept {
      return when_all_child(std::coroutine_handle<promise_type>::from_promise(*this));
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    struct final_awaiter {
      bool await_ready() noexcept { return false; }
      std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> self) noexcept {
        when_all_state& s = self.promise().state();
        auto* mine = reinterpret_cast<when_all_child*>(self.promise().join - async_join_tag +
                                                       sizeof(when_all_state));
        while (mine->h != self)
          ++mine;
        mine->h = nullptr;
        self.destroy();
        if (--s.remaining == 0)
          return s.parent;
        return std::noop_coroutine();
      }
      void await_resume() noexcept {}
    };
    final_awaiter final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    // The body awaits through child_awaiter, which cannot throw.
    [[noreturn]] void unhandled_exception() noexcept {
      vtr::panic("exception escaped a when_all child");
    }
  };
  explicit when_all_child(std::coroutine_handle<promise_type> frame) noexcept : h(frame) {}
  when_all_child(when_all_child&& other) noexcept : h(std::exchange(other.h, {})) {}
  when_all_child& operator=(when_all_child&&) = delete;
  ~when_all_child() {
    if (h)
      h.destroy();
  }
  // Runs the child to its first suspension or its end.
  void start() noexcept { h.resume(); }

  std::coroutine_handle<promise_type> h; // the frame; null once the child has ended
};
// The link is where the walk reads a header's continuation (async_frame.hpp).
static_assert(offsetof(when_all_child::promise_type, join) == offsetof(async_frame, continuation));
static_assert(sizeof(unsigned char*) == sizeof(std::coroutine_handle<>));
static_assert(alignof(when_all_child::promise_type) <= 2 * sizeof(void*));
static_assert(alignof(when_all_state) > async_join_tag);

// Awaits a child's task like task::awaiter, but moves what its body let escape into the
// state when the state holds none yet (a later one stays in the task's frame and is
// released with it, when the child ends), instead of rethrowing it: the first child's
// exception keeps the record it was given where it was thrown.
template <class T>
struct child_awaiter {
  std::coroutine_handle<task_promise<T>> task_frame; // owned by the child's task parameter
  bool await_ready() noexcept { return false; }
  std::coroutine_handle<>
  await_suspend(std::coroutine_handle<when_all_child::promise_type> child) noexcept {
    task_frame.promise().continuation = child;
    return task_frame;
  }
  // The child is the task's continuation, so the awaiter holds only the task's frame.
  void await_resume() noexcept {
    std::exception_ptr& failure = task_frame.promise().failure;
    if (failure) [[unlikely]] {
      when_all_state& s = std::coroutine_handle<when_all_child::promise_type>::from_address(
                              task_frame.promise().continuation.address())
                              .promise()
                              .state();
      if (!s.failure)
        swap(s.failure, failure); // the library's own, by argument-dependent lookup
    }
  }
};

template <class T>
when_all_child when_all_run(task<T> t) {
  VTR_ASSERT(t.valid() && !t.done());
  co_await child_awaiter<T>{t.handle()};
}

template <std::size_t N>
struct VTR_CORO_AWAIT_ELIDABLE when_all_awaiter {
  // One extra count is held while starting children, so a child that finishes during
  // start-up can never resume the parent while this loop still touches the awaiter.
  when_all_state state{{N + 1, {}}};
  // The children that have not ended. Right behind the state, where one that ends finds
  // itself, and destroyed before it, since a child that ends meanwhile still counts down.
  // Such a one never resumes the parent: the child being destroyed is never counted.
  std::array<when_all_child, N> children;

  when_all_awaiter(std::array<when_all_child, N> c) noexcept : children(std::move(c)) {}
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
    return await_suspend(std::coroutine_handle<>{parent});
  }
  // From an awaiter that wraps this one and passes the parent on type-erased: not
  // checked, as task's awaiter.
  bool await_suspend(std::coroutine_handle<> parent) noexcept {
    static_assert(N == 0 || sizeof(when_all_awaiter) ==
                                sizeof(when_all_state) + N * sizeof(when_all_child),
                  "nothing lies between the state and the children, or behind them");
    state.parent = parent;
    for (auto& c : children)
      c.h.promise().join = reinterpret_cast<unsigned char*>(this) + async_join_tag;
    for (auto& c : children)
      c.start();
    // All finished synchronously: continue without suspending. Otherwise the last child
    // to finish resumes the parent.
    return --state.remaining != 0;
  }
  void await_resume() {
    if (state.failure) [[unlikely]]
      rethrow_kept(state.failure);
  }
};
} // namespace detail

// An awaitable that runs every task and resumes the awaiter when all have finished; await
// it at once (`co_await when_all(f(), g())`). Destroying the coroutine that awaits it
// destroys the tasks that have not ended, the last one first, as destroying a coroutine
// that awaits one task does; none of them may do it, since it would destroy itself while
// it runs. Never awaited, it frees the tasks unstarted.
// Throws: the first exception a child let escape, once all have finished.
template <class... T>
detail::when_all_awaiter<sizeof...(T)> when_all(VTR_CORO_AWAIT_ELIDABLE_ARGUMENT task<T>... tasks) {
  return {{detail::when_all_run(std::move(tasks))...}};
}

} // namespace vtr
