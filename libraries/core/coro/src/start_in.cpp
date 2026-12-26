// What vtr::start_in (start_in.hpp) keeps while its tasks run. Three frames: the holder,
// which the owner's variable has, the run, and the task in it.
//
// Whether a task runs cannot be read from its frame, so each stretch of it, from an answer or
// the start to the next wait, is listed here while it lasts (`stretch`). A run that is given
// up in one of its own stretches is destroyed at the end of the outermost.
//
// A run that is destroyed must wait for callbacks alone. Whoever else holds its handle
// would resume a frame that is gone, and nothing in a frame says for whom it waits. So the
// callbacks that lead to the run have to account for all of it (`waits_for_callbacks`).
#include <atomic>
#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/start_in.hpp>

namespace vtr::detail {

namespace {

using run_handle = std::coroutine_handle<task_promise<void>>;

// On the stack of what resumes; the innermost first.
struct stretch {
  const void* run;       // the frame below the last one that waits: a run's, or somebody's
  stretch* outer;        // the one that it began in
  run_handle given_up{}; // the run, once it is to go at the end of this stretch
};
stretch*& stretches() noexcept {
#if __STDC_HOSTED__
  constinit static thread_local stretch* innermost = nullptr;
  return innermost;
#else
  constinit static stretch* of_core[VTR_ALLOC_MAX_CPUS] = {};
#if VTR_ALLOC_MAX_CPUS == 1
  return of_core[0];
#else
  const unsigned core = vtr_cpu_index();
  VTR_ASSERT(core < VTR_ALLOC_MAX_CPUS);
  return of_core[core];
#endif
#endif
}

async_frame& header_at(void* frame) noexcept {
  return std::coroutine_handle<async_frame>::from_address(frame).promise();
}

void end(stretch& ended) noexcept {
  stretches() = ended.outer;
  if (ended.given_up)
    give_up(ended.given_up);
}

// An answer's way to go on, from the first start_in on.
void resume_listed(callback_front& wait) noexcept {
  if (!wait.waiter)
    return;
  const void* const none = std::noop_coroutine().address();
  void* below = nullptr;
  for (void* at = wait.waiter.address();;) {
    void* const next = awaiter_of(header_at(at), below, none, [](const async_join&) {});
    if (next == nullptr)
      break;
    below = std::exchange(at, next);
  }
  stretch now{below, stretches()};
  stretches() = &now;
  wait.waiter.resume();
  end(now);
}

// Whether the run, which is suspended, waits for callbacks alone. They then resume nobody
// any more: what one of them leads to may lie outside of the run, in a task_awaiter that
// somebody else owns, and what goes with the run may still answer another.
//
// The run is a whole. Where it waits for several tasks, each that has not ended has an equal
// share of it, and a callback stands for the share it comes from. All of them together are
// the whole only when nothing is missing: a task without a callback has at least the share
// of the smallest one seen, since it hangs on a join that led to one, and what division
// loses is far less.
bool waits_for_callbacks(const void* run) noexcept {
  constexpr std::uint64_t whole = std::uint64_t{1} << 62;
  const void* const none = std::noop_coroutine().address();
  std::uint64_t missing = whole, smallest = whole;
  std::uint32_t place = 0;
  while (missing >= smallest) {
    auto* const wait = static_cast<callback_front*>(next_wait(place));
    if (wait == nullptr)
      return false;
    if (wait->answered != &resume_listed || !wait->waiter)
      continue;
    std::uint64_t share = whole;
    const void* below = nullptr;
    void* at = wait->waiter.address();
    while (at != nullptr && at != run) {
      void* const next = awaiter_of(header_at(at), below, none,
                                    [&](const async_join& join) { share /= join.remaining; });
      below = std::exchange(at, next);
    }
    if (at == nullptr)
      continue;
    wait->waiter = {};
    missing -= share;
    smallest = share < smallest ? share : smallest;
  }
  return true;
}

} // namespace

void give_up(run_handle work) noexcept {
  stretch* outermost = nullptr;
  for (stretch* s = stretches(); s != nullptr; s = s->outer)
    if (s->run == work.address())
      outermost = s;
  if (outermost != nullptr) {
    work.promise().continuation = std::noop_coroutine(); // the holder goes now
    outermost->given_up = work;
    return;
  }
  const bool began = static_cast<bool>(work.promise().continuation);
  if (began && !work.done() && !waits_for_callbacks(work.address())) [[unlikely]]
    vtr::panic("vtr::start_in: a task was given up while it waited for something that is no "
               "vtr::callback");
  work.destroy();
}

task<void> hold(given_up_at_end held) { co_await task<void>::awaiter{held.work()}; }

void start_held(task<void>& place, task<void> holder, run_handle work) noexcept {
  resume_by.store(&resume_listed, std::memory_order_relaxed);
  const auto frame = holder.handle();
  stretch first{work.address(), stretches()};
  stretches() = &first;
  place = std::move(holder);
  if (first.given_up) { // by what went with the task that was there: it has not begun
    stretches() = first.outer;
    work.destroy();
    return;
  }
  frame.resume();
  end(first);
}

} // namespace vtr::detail
