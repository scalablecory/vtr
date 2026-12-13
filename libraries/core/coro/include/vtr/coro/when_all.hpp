// Runs child tasks concurrently and resumes the parent when all have finished. Needs no
// scheduler: children run inline until they suspend, and whoever resumes the last child
// to finish resumes the parent. Results are discarded; children report through their own
// outputs. Separate header so code that does not use it carries none of it.
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <vtr/coro/task.hpp>

namespace vtr {

namespace detail {
// Shared by a when_all awaiter and its children.
struct when_all_state {
  std::size_t remaining;          // children not finished, plus one while starting them
  std::coroutine_handle<> parent; // resumed by the child that brings remaining to zero
};

struct when_all_child {
  struct promise_type : frame_allocation {
    when_all_state* state = nullptr;
    when_all_child get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    struct final_awaiter {
      bool await_ready() noexcept { return false; }
      std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> self) noexcept {
        when_all_state* s = self.promise().state;
        self.destroy();
        if (--s->remaining == 0)
          return s->parent;
        return std::noop_coroutine();
      }
      void await_resume() noexcept {}
    };
    final_awaiter final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    [[noreturn]] void unhandled_exception() noexcept { vtr::panic("exception escaped a task"); }
  };
  std::coroutine_handle<promise_type> h;
};

template <class T>
when_all_child when_all_run(task<T> t) {
  (void)co_await std::move(t);
}

template <std::size_t N>
struct when_all_awaiter {
  std::array<when_all_child, N> children;
  // One extra count is held while starting children, so a child that finishes during
  // start-up can never resume the parent while this loop still touches the awaiter.
  when_all_state state{N + 1, {}};
  bool started = false;

  when_all_awaiter(std::array<when_all_child, N> c) noexcept : children(c) {}
  when_all_awaiter(const when_all_awaiter&) = delete;
  when_all_awaiter& operator=(const when_all_awaiter&) = delete;
  // Never awaited: the children never ran, and their frames are freed here. Awaited: each
  // child freed its own frame when it finished. Destroying the parent while children still
  // run (they would resume it) is a contract violation.
  ~when_all_awaiter() {
    if (!started) {
      for (auto& c : children)
        c.h.destroy();
      return;
    }
    VTR_ASSERT(state.remaining == 0);
  }
  bool await_ready() noexcept { return N == 0; }
  bool await_suspend(std::coroutine_handle<> parent) noexcept {
    started = true;
    state.parent = parent;
    for (auto& c : children)
      c.h.promise().state = &state;
    for (auto& c : children)
      c.h.resume();
    // All finished synchronously: continue without suspending. Otherwise the last child
    // to finish resumes the parent.
    return --state.remaining != 0;
  }
  void await_resume() noexcept {}
};
} // namespace detail

// An awaitable that runs every task and resumes the awaiter when all have finished; await
// it at once (`co_await when_all(f(), g())`). The awaiter must not be destroyed while a
// child still runs (asserted); never awaited, it frees the children unstarted.
template <class... T>
detail::when_all_awaiter<sizeof...(T)> when_all(task<T>... tasks) {
  return {{detail::when_all_run(std::move(tasks))...}};
}

} // namespace vtr
