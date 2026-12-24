// The children of a racing connect (connect.hpp): coroutines the connect starts and does
// not await, each a lookup or a connection attempt, which wake it when they end. Needs no
// executor: the connect sleeps on its timer service with the group's `wake` token, and a
// child ending cancels that sleep (the timer service resumes the connect from its own
// loop, never inside the child's end). Shaped like `when_all`'s children
// (`libraries/core/coro/include/vtr/coro/when_all.hpp`) for a number of children known only
// at run time. A child has no async frame header (decision 0107 item 1): its promise holds
// the group's address plus async_end_tag where a header's continuation would be, so a walk
// from a task the child awaits names the child and ends there, and the exception its body
// lets escape goes straight into the group's slot (vtr_coro_store_exception, which the
// capture does not wrap).
#pragma once

#include <coroutine>
#include <cstddef>
#include <exception>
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
  bool refused = false;       // a child's frame was refused; set by race_start
};

// A child coroutine: started by race_start, it frees its own frame when its body ends,
// then wakes the group. Its frame comes from where frame.hpp says (the connector's
// `Frames`, as a member coroutine of a frame_allocator_owner). A refused frame is a child
// with no handle, not a throw: the connect cannot leave while the others run.
struct race_child {
  // The link, in a base of its own: with two empty bases before it, the Microsoft ABI would
  // not put it first.
  struct linked : async_linked {
    // The group's address plus async_end_tag; set by race_start before the child runs.
    unsigned char* link = nullptr;
    race_group& group() const noexcept {
      return *reinterpret_cast<race_group*>(link - async_end_tag);
    }
  };
  struct promise_type : linked, ::vtr::detail::frame_allocation {
    race_child get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    template <frame_allocator_owner Self, class... Args>
    VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t size, Self& self,
                                                     Args&...) noexcept {
      return frame_try_allocate(size, self.coroutine_frame_allocator());
    }
    static race_child get_return_object_on_allocation_failure() noexcept { return {}; }
    std::suspend_always initial_suspend() noexcept { return {}; }
    struct final_awaiter {
      bool await_ready() noexcept { return false; }
      void await_suspend(std::coroutine_handle<promise_type> self) noexcept {
        race_group& g = self.promise().group();
        self.destroy();
        --g.live;
        g.wake.request_cancel();
      }
      void await_resume() noexcept {}
    };
    final_awaiter final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    // Keeps the first child's exception in the group (one exception slot at most, as
    // when_all); a later one is released at the handler's end.
    void unhandled_exception() noexcept {
      race_group& g = group();
      if (!g.failure)
        vtr_coro_store_exception(&g.failure);
    }
  };
  std::coroutine_handle<promise_type> handle;
};
// The link is where the walk reads a header's continuation (async_frame.hpp).
static_assert(offsetof(race_child::promise_type, link) == offsetof(async_frame, continuation));
static_assert(alignof(race_child::promise_type) <= 2 * sizeof(void*));
static_assert(alignof(race_group) > async_end_tag);

// Starts `child` in `group`: it runs until its first suspension (or its end). One whose
// frame was refused is noted in the group.
inline void race_start(race_group& group, race_child child) noexcept {
  if (!child.handle) [[unlikely]] {
    group.refused = true;
    return;
  }
  child.handle.promise().link = reinterpret_cast<unsigned char*>(&group) + async_end_tag;
  ++group.live;
  child.handle.resume();
}

} // namespace vtr::dns::detail
