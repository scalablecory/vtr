// Starting a task with no awaiting parent. The starter frame owns the task and destroys
// itself when the task completes, then calls an optional completion hook. Used by
// executors and by tests that drive tasks without an executor. A program uses vtr::start
// (vtr/coro/start.hpp), which takes a call for what the task throws; with an executor,
// exec::run (vtr/exec/launch.hpp) starts the first task and exec::with_scope the others:
// both hand on what a task throws.
//
// A detached task has no awaiter to rethrow to (decision 0096 item 6): an exception that
// leaves it goes to the hook's `on_failure` when it has one (a task_scope keeps the first
// for its join), and otherwise panics with the task's name and the exception's type:
// "exception escaped the detached task NAME (TYPE)". The starter awaits the task without
// rethrowing, so its own frame, the hook calls and the executor loop above it stay
// `noexcept`.
//
// Who destroys the handle of a task that has not ended, in place of letting it run to its
// end, sees to one thing: whatever the task waits for lets go of it when its awaiter is
// destroyed, as vtr::callback does and a hand-written awaiter need not. A task that it waits
// for with `co_await` goes with it, since the await took that one (task.hpp). So do the
// tasks of a when_all, a when_any, a with_scope or a task_awaiter that was awaited where it
// was made (`co_await when_all(f(), g())`). One that was kept outside of the frame that
// waits does not: it goes on, and resumes a frame that is gone.
#pragma once

#include <coroutine>
#include <cstddef>
#include <exception>
#include <typeinfo>
#include <vtr/coro/task.hpp>

namespace vtr {

// Called when a detached task finishes. Intrusive, so starting needs no allocation beyond
// the starter frame itself.
// The hook must outlive the task.
struct detached_hook {
  // Called once, from the starter's frame after the task finished and just before that
  // frame frees itself; null calls nothing.
  void (*on_done)(detached_hook* self) noexcept = nullptr;
  // Called before on_done when the task ended with an exception, with that exception;
  // null panics instead (the header comment). Runs in no handler, so it may rethrow
  // nothing: it keeps or drops the exception, on the starting core.
  void (*on_failure)(detached_hook* self, std::exception_ptr failure) noexcept = nullptr;
};

namespace detail {

// The type of a kept exception, or null when it cannot be named: libstdc++ answers it;
// with another library it is thrown again to a handler, which names only what derives
// from std::exception (every vtr kind). For escaped_detached only, which is never inlined:
// a handler inlined into a coroutine fails on Windows (decision 0210 item 9).
inline const std::type_info* exception_type(const std::exception_ptr& failure) noexcept {
#if defined(__GLIBCXX__)
  return failure.__cxa_exception_type();
#else
  try {
    std::rethrow_exception(failure);
  } catch (const std::exception& thrown) {
    return &typeid(thrown);
  } catch (...) {
    return nullptr;
  }
#endif
}

// The panic of escaped_detached, below.
[[noreturn, gnu::always_inline]] inline void
panic_escaped(const char* name, const std::exception_ptr& failure) noexcept {
  char message[160];
  std::size_t at = 0;
  const auto append = [&](const char* text) noexcept {
    while (*text != '\0' && at + 1 < sizeof(message))
      message[at++] = *text++;
  };
  append("exception escaped the detached task ");
  append(name != nullptr ? name : "(unnamed)");
  if (const std::type_info* type = exception_type(failure)) {
    append(" (");
    append(type->name());
    append(")");
  }
  message[at] = '\0';
  vtr::panic(message);
}

// Panics for an exception that left a detached task with no hook to take it. A program that
// calls throw_trace::print_uncaught has the trace printed first
// (libraries/core/throw-trace/src/uncaught.cpp, which has the other end of both forms): its
// strong definition takes the place of this weak one at link time. A COFF linker refuses that
// for a function in a header, so on Windows there is a pointer to set instead.
#ifdef _WIN32
inline constinit void (*before_escape_panic)(const std::exception_ptr&) noexcept = nullptr;
[[noreturn, gnu::cold, gnu::noinline]] inline void
escaped_detached(const char* name, const std::exception_ptr& failure) noexcept {
  if (before_escape_panic != nullptr)
    before_escape_panic(failure);
  panic_escaped(name, failure);
}
#elifdef VTR_CORO_ESCAPED_DETACHED_ELSEWHERE // defined by that file alone
[[noreturn]] void escaped_detached(const char* name, const std::exception_ptr& failure) noexcept;
#else
[[noreturn, gnu::cold, gnu::weak]] void
escaped_detached(const char* name, const std::exception_ptr& failure) noexcept {
  panic_escaped(name, failure);
}
#endif

struct detached_starter {
  // The starter ends a chain (async_frame.hpp) with no header of its own, so a program
  // pays nothing for the chain here: its promise's only member, where a header's
  // continuation would be, is the frame of the task it runs, and the walk stops at a
  // frame whose continuation leads back to the frame it came from.
  struct promise_type : frame_allocation {
    // The task's frame, owned: set by make_detached right after the ramp (before the
    // body runs), destroyed with this promise. Not a parameter of run_detached, which GCC
    // would copy into the frame beside it.
    std::coroutine_handle<task_promise<void>> task_frame;
    promise_type() noexcept {} // NOLINT(*-member-init): make_detached sets task_frame
    promise_type(const promise_type&) = delete;
    promise_type& operator=(const promise_type&) = delete;
    ~promise_type() { task_frame.destroy(); }
    detached_starter get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    // The starter's frame never throws: a refusal is an empty starter, which make_detached
    // turns into a spawn that says no (decision 0124: out of memory fails the spawn).
    VTR_ALLOC_FORCE_INLINE static void* operator new(std::size_t n) noexcept {
      return frame_try_allocate(n, alloc::default_pool{});
    }
    static detached_starter get_return_object_on_allocation_failure() noexcept { return {}; }
    std::suspend_always initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    // The body awaits through settle_awaiter and calls only noexcept hooks.
    [[noreturn]] void unhandled_exception() noexcept {
      vtr::panic("exception escaped a detached task's starter");
    }
  };
  std::coroutine_handle<promise_type> h;
};
// The member is where the walk reads a header's continuation (async_frame.hpp).
static_assert(offsetof(detached_starter::promise_type, task_frame) ==
              offsetof(async_frame, continuation));
static_assert(sizeof(std::coroutine_handle<task_promise<void>>) == sizeof(std::coroutine_handle<>));
static_assert(alignof(detached_starter::promise_type) <= 2 * sizeof(void*));

// Awaits the starter's task like task::awaiter but leaves what its body let escape in the
// promise, for the starter to hand on: no rethrow, so the starter's body cannot throw.
struct settle_awaiter {
  std::coroutine_handle<task_promise<void>> task_frame; // the awaited task's, set at suspend
  bool await_ready() noexcept { return false; }
  std::coroutine_handle<>
  await_suspend(std::coroutine_handle<detached_starter::promise_type> caller) noexcept {
    task_frame = caller.promise().task_frame;
    task_frame.promise().continuation = caller;
    return task_frame;
  }
  // The finished task's frame, still owned by the starter's promise.
  std::coroutine_handle<task_promise<void>> await_resume() noexcept { return task_frame; }
};

// The starter's body; the task comes in its promise (make_detached).
inline detached_starter run_detached(detached_hook* hook, const char* name) {
  const auto task_frame = co_await settle_awaiter{};
  if (std::exception_ptr failure = std::exchange(task_frame.promise().failure, nullptr)) {
    if (hook == nullptr || hook->on_failure == nullptr)
      escaped_detached(name, failure);
    // Microsoft's exception_ptr has no move constructor, only a copy.
    hook->on_failure(hook, std::move(failure)); // NOLINT(performance-move-const-arg)
  }
  if (hook && hook->on_done)
    hook->on_done(hook);
}
} // namespace detail

// Returns the starter's handle without running it; resume it (or post it to an executor)
// to start the task. The starter frees itself when the task completes. `name` (a string
// that outlives the task, or null) names the task in the panic for an exception nothing
// takes (the header comment). A null handle when the starter's frame was refused (out of
// memory): `t` is destroyed unstarted, and nothing calls `hook`.
inline std::coroutine_handle<> make_detached(task<void> t, detached_hook* hook = nullptr,
                                             const char* name = nullptr) noexcept {
  VTR_ASSERT(t.valid() && !t.done());
  const auto starter = detail::run_detached(hook, name).h;
  if (!starter) [[unlikely]]
    return {};
  starter.promise().task_frame = t.release();
  return starter;
}

// Starts the task now; it runs until its first suspension. False when its starter's frame
// was refused: the task is destroyed unstarted (make_detached).
inline bool start_detached(task<void> t, detached_hook* hook = nullptr,
                           const char* name = nullptr) noexcept {
  const std::coroutine_handle<> h = make_detached(std::move(t), hook, name);
  if (!h) [[unlikely]]
    return false;
  h.resume();
  return true;
}

} // namespace vtr
