// The children of a racing connect (connect.hpp): coroutines the connect starts and does
// not await, each a lookup or a connection attempt, which wake it when they end. Needs no
// executor: the connect sleeps on its timer service with the group's `wake` token, and a
// child ending cancels that sleep (the timer service resumes the connect from its own
// loop, never inside the child's end). Shaped like `when_all`'s children
// (`libraries/core/coro/include/vtr/coro/when_all.hpp`) for a number of children known only
// at run time, but with an async frame header: a child's own body throws, so it keeps the
// boundary that a `when_all` child, which only runs a task, does without.
#pragma once

#include <coroutine>
#include <cstddef>
#include <exception>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::dns::detail {

// What a connect shares with its children. It must outlive them: the connect returns only
// once `live` is zero (asserted by the destructor).
struct race_group {
  race_group() noexcept = default;
  race_group(const race_group&) = delete;
  race_group& operator=(const race_group&) = delete;
  ~race_group() { VTR_ASSERT(live == 0); }

  std::size_t live = 0;       // children started and not ended; changed by start and the ends
  io::cancel_source wake;     // canceled by each child's end; the connect resets it
  std::exception_ptr failure; // the first exception a child let escape, until rethrown
};

// A child coroutine: started by race_start, it frees its own frame when its body ends,
// then wakes the group. Its frame comes from where frame.hpp says (the connector's
// `Frames`, as a member coroutine of a frame_allocator_owner).
struct race_child {
  struct promise_type : async_frame, ::vtr::detail::frame_allocation {
    race_group* group = nullptr; // set by race_start
    race_child get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    struct final_awaiter {
      bool await_ready() noexcept { return false; }
      void await_suspend(std::coroutine_handle<promise_type> self) noexcept {
        race_group* g = self.promise().group;
        self.destroy();
        --g->live;
        g->wake.request_cancel();
      }
      void await_resume() noexcept {}
    };
    final_awaiter final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    // Keeps the first child's exception in the group (one exception slot at most, as
    // when_all); a later one is released here.
    void unhandled_exception() noexcept {
      vtr_coro_keep_exception(&failure);
      if (!group->failure)
        group->failure = std::exchange(failure, nullptr);
      failure = nullptr;
    }
  };
  std::coroutine_handle<promise_type> handle;
};

// Starts `child` in `group`: it runs until its first suspension (or its end).
inline void race_start(race_group& group, race_child child) noexcept {
  child.handle.promise().group = &group;
  ++group.live;
  child.handle.resume();
}

} // namespace vtr::dns::detail
