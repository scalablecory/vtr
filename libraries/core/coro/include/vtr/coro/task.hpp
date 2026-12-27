// Lazy, move-only coroutine task (decision 0013). A task does nothing until awaited;
// awaiting transfers control symmetrically and resumes the awaiter when the task finishes.
// No scheduler is involved: who resumes a suspended task is decided by whatever it awaits.
//
// Contract:
//  - A task is awaited at most once, as an rvalue (`co_await std::move(t)` or
//    `co_await f()`), while it holds a frame that has not finished (asserted).
//  - The task object owns the frame until the await takes it: `t` holds none after
//    `co_await std::move(t)`.
//  - What a task holds is released in this order: the locals of its body when the body ends,
//    before the awaiting coroutine goes on; then its parameters (a lease or a lock passed by
//    value) and its frame, at the end of the full-expression with the `co_await`, after the
//    result is used there and before the next statement. Those of a task never awaited go
//    with the task.
//  - So a result that refers to a parameter of the task is good until the end of that
//    statement. As the range of a `for` it is not: there Windows releases before the loop
//    and Linux after it. Bind the result first.
//  - What a task refers to must live until the await ends, also where `t` itself does not:
//    after `co_await std::move(s.run)`, `s` may go only if the task uses nothing of it.
//  - A task must not destroy the coroutine that waits for it and go on: it would destroy
//    itself while it runs.
//  - Destroying a task frees its frame whatever its state, and with it every task that it is
//    waiting for, wherever that one was made: nothing goes on in a frame that is gone.
//    Destroying one suspended inside an operation abandons that operation; the operation,
//    not the frame, owns its buffer until terminal completion (async-io).
//  - An exception that leaves the body is stored in the promise and rethrown by the await
//    (`co_await` rethrows it; decision 0096 item 5): it crosses any chain of awaits with the
//    standard semantics, one rethrow per frame. Until the await, or the task's destruction, the
//    stored `std::exception_ptr` holds the exception. Cancellation is never thrown: it is the value
//    the awaited operation returns.
//  - A task, its stored exception and its await stay on one core: the executors resume a
//    task only on their own core, and a no-OS runtime panics on an `exception_ptr` used
//    on another core.
// Frames come from the allocation chosen in `vtr/coro/frame.hpp`.
//
// Frame elision (decision 0096 item 5): `task` is `VTR_CORO_AWAIT_ELIDABLE`. A call
// awaited at once as a prvalue (`co_await f(...)`) is a safe elide context: Clang 20 at
// -O1 and above places the callee's frame inside the caller's and calls no operator new
// for it. The attribute's precondition is that such a callee's frame cannot outlive the
// await, which holds because the task that the await takes owns the frame and is destroyed
// at the end of the full-expression, and the await never releases it. A task stored and awaited
// later (`co_await std::move(t)`) or handed to a runner is not elided. GCC ignores the
// attribute and never elides a task's frame. `coro_elide_test` counts the frames.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/frame.hpp>

namespace vtr {

template <class T = void>
class task;

namespace detail {

// Whether a class passed by value lives to the end of the full-expression with the call, as
// in the Itanium C++ ABI, or is destroyed when the call returns, as in Microsoft's. No macro
// says it (Clang defines __GXX_ABI_VERSION for a UEFI target, whose ABI is Microsoft's), and
// Clang's constant evaluation answers as Microsoft's ABI on every target. The layout tells
// the two apart: only Microsoft's gives a second empty base a byte. `coro_lifetime_test`
// checks it against a call, and `coro_exceptions` in the no-OS images.
struct empty_base {};
struct other_empty_base {};
struct with_two_empty_bases : empty_base, other_empty_base {
  int value;
};
inline constexpr bool parameter_outlives_call = sizeof(with_two_empty_bases) == sizeof(int);

// Rethrows what `slot` holds, leaving it null. Not `noexcept`: an exception leaves through
// it (on Arm a `noreturn noexcept` function would not save its callee-saved registers).
[[noreturn, gnu::noinline, gnu::cold]] inline void rethrow_kept(std::exception_ptr& slot) {
  std::rethrow_exception(std::exchange(slot, nullptr));
}

// The promise part shared by every task: lazy start, and symmetric transfer back to the
// awaiter at the end. Its header (async_frame.hpp) holds the continuation, set by
// task::awaiter (the no-op coroutine for a task a runner starts without awaiting it), and
// the exception that ended the body, until the awaiter rethrows it.
struct task_promise_base : async_frame, frame_allocation {
#if VTR_ASYNC_FRAMES
  async_start initial_suspend() noexcept { return {*this}; }
#else
  std::suspend_always initial_suspend() noexcept { return {}; }
#endif
  struct final_awaiter {
    bool await_ready() noexcept { return false; }
    template <class P>
    std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept {
#if VTR_ASYNC_FRAMES
      detail::async_leave(h.promise());
#endif
      return h.promise().continuation;
    }
    void await_resume() noexcept {}
  };
  final_awaiter final_suspend() noexcept { return {}; }
  // Called inside the body's implicit handler: keeps the exception for the awaiter.
  void unhandled_exception() noexcept { vtr_coro_keep_exception(&failure); }
  // Throws the stored exception, if any, giving up the promise's reference to it.
  void rethrow_failure() {
    if (failure) [[unlikely]]
      rethrow_kept(failure);
  }
};

// A T aligned to more than two pointers, in room that is not, placed where its alignment
// falls. A promise aligned further than that lies where neither the walk through the awaiting
// frames (async_frame.hpp) nor Microsoft's coroutine_handle looks for it.
template <class T>
class placed_result {
public:
  template <class U>
  explicit placed_result(U&& v) noexcept(std::is_nothrow_constructible_v<T, U&&>) {
    ::new (static_cast<void*>(place())) T(std::forward<U>(v));
  }
  placed_result(const placed_result&) = delete;
  placed_result& operator=(const placed_result&) = delete;
  ~placed_result() { std::launder(place())->~T(); }
  operator T() && { return std::move(*std::launder(place())); }

private:
  static constexpr std::size_t room_align = 2 * sizeof(void*);
  T* place() noexcept {
    const auto at = reinterpret_cast<std::uintptr_t>(room_);
    return reinterpret_cast<T*>(room_ + (alignof(T) - at % alignof(T)) % alignof(T));
  }
  alignas(room_align) unsigned char room_[sizeof(T) + alignof(T) - room_align];
};

// Holds the co_return value of a task<T> until the awaiter takes it.
template <class T>
struct task_promise : task_promise_base {
  using stored = std::conditional_t<(alignof(T) > 2 * sizeof(void*)), placed_result<T>, T>;
  task_promise() noexcept {}
  ~task_promise() {
    if (has_value)
      value.~stored();
  }
  task<T> get_return_object() noexcept;
  template <class U>
    requires std::is_constructible_v<T, U&&>
  void return_value(U&& v) noexcept(std::is_nothrow_constructible_v<T, U&&>) {
    ::new (static_cast<void*>(&value)) stored(std::forward<U>(v));
    has_value = true;
  }
  // Moves the result out; the body must have returned a value (asserted): the awaiter
  // calls it only after rethrow_failure found none.
  T take() noexcept {
    VTR_ASSERT(has_value);
    return std::move(value);
  }
  union {
    stored value; // constructed by return_value, destroyed with the promise
  };
  bool has_value = false; // whether `value` is constructed
};

template <>
struct task_promise<void> : task_promise_base {
  task<void> get_return_object() noexcept;
  void return_void() noexcept {}
  void take() noexcept {}
};

} // namespace detail

// A lazy coroutine producing a T; the contract is at the top of this file. Never
// [[clang::trivial_abi]]: such a parameter ends with its call, and the await relies on one
// that lives to the end of the full-expression (parameter_outlives_call would not see it).
template <class T>
class [[nodiscard]] VTR_CORO_AWAIT_ELIDABLE task {
public:
  using promise_type = detail::task_promise<T>;
  using handle_type = std::coroutine_handle<promise_type>;
  using value_type = T;
#if VTR_ASYNC_FRAMES
  // Awaited as it is (async_frame::await_transform), so its frame can still be elided: its
  // awaiter keeps the frames itself.
  static constexpr bool enters_async_frames = true;
#endif

  task() noexcept = default;
  explicit task(handle_type h) noexcept : h_(h) {}
  task(task&& o) noexcept : h_(std::exchange(o.h_, {})) {}
  // Holds `o`'s frame before its own old one goes: what that frame's locals do on their way
  // out finds the new one here, and may assign again.
  task& operator=(task&& o) noexcept {
    const handle_type now = std::exchange(o.h_, {});
    if (const handle_type old = std::exchange(h_, now))
      old.destroy();
    return *this;
  }
  // Empty before its frame goes, too: a local of the task may assign to the variable.
  ~task() {
    if (const handle_type old = std::exchange(h_, {}))
      old.destroy();
  }

  [[nodiscard]] bool valid() const noexcept { return static_cast<bool>(h_); } // holds a frame
  [[nodiscard]] bool done() const noexcept { return h_ && h_.done(); }        // the body finished

  // Starts (or resumes) the task by symmetric transfer and returns its result when it
  // finishes; the awaiting coroutine is resumed from the task's final suspend.
  // Throws: what the task's body let escape, rethrown.
  struct awaiter {
#if VTR_ASYNC_FRAMES
    static constexpr bool enters_async_frames = true; // await_transform passes it through
#endif
    handle_type h;
    bool await_ready() noexcept { return false; }
    // The caller is a coroutine whose promise starts with an async frame (async_frame.hpp),
    // so the chain from this task can be walked through it. Always inline: the check is
    // compile-time only, and GCC at -Og would otherwise emit one forwarder per caller type.
    template <class P>
    [[gnu::always_inline]] std::coroutine_handle<>
    await_suspend(std::coroutine_handle<P> caller) noexcept {
      static_assert(is_async_frame_promise<P>,
                    "a vtr::task is awaited from a coroutine whose promise derives first "
                    "from vtr::async_frame (vtr/coro/async_frame.hpp)");
#if VTR_ASYNC_FRAMES
      // The caller leaves, and the task keeps where it waits (async_frame.hpp); a caller with
      // no header does neither.
      if constexpr (std::is_base_of_v<async_frame, P>)
        vtr_async_await(&static_cast<async_frame&>(caller.promise()), &h.promise());
#endif
      return await_suspend(std::coroutine_handle<>{caller});
    }
    // From an awaiter that wraps this one and passes the caller on type-erased
    // (async-io's legacy_op): not checked, the wrapper's caller is trusted to be one.
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
      h.promise().continuation = caller;
      return h;
    }
    T await_resume() {
#if VTR_ASYNC_FRAMES
      // A recorded site says the caller has a header, and left: it enters again.
      if (h.promise().site != 0)
        detail::async_enter_left(
            std::coroutine_handle<async_frame>::from_address(h.promise().continuation.address())
                .promise());
#endif
      h.promise().rethrow_failure();
      return h.promise().take();
    }
  };
  // `co_await` takes the task: `t`, which holds an unfinished frame (asserted), lies in the
  // frame that waits, so the two are destroyed together. For `co_await f()` it is the very
  // object that `f` returned, and only `co_await std::move(other)` moves one.
  // Where a parameter ends with its call instead, the awaiter owns the frame (it does not
  // elsewhere, since Clang loses sight of a frame that an awaiter owns, and elides fewer).
  struct owning_awaiter : awaiter {
    explicit owning_awaiter(handle_type taken) noexcept : awaiter{taken} {}
    owning_awaiter(const owning_awaiter&) = delete;
    owning_awaiter& operator=(const owning_awaiter&) = delete;
    ~owning_awaiter() { this->h.destroy(); }
  };
  friend std::conditional_t<detail::parameter_outlives_call, awaiter, owning_awaiter>
  operator co_await(task t) noexcept {
    VTR_ASSERT(t.h_ && !t.h_.done());
    if constexpr (detail::parameter_outlives_call)
      return awaiter{t.h_};
    else
      return owning_awaiter{t.release()};
  }
  // For a class that keeps the task and awaits it through an awaiter of its own, by the name
  // `std::move(t).operator co_await()`: the task keeps the frame and must outlive the wait. A
  // template, so that `co_await` takes the function above.
  template <int = 0>
  awaiter operator co_await() && noexcept {
    VTR_ASSERT(h_ && !h_.done());
    return awaiter{h_};
  }

  // For runners (executor, detached starters): give up ownership of the frame; the caller
  // then destroys it.
  handle_type release() noexcept { return std::exchange(h_, {}); }
  // The frame, still owned by the task (null when it holds none).
  handle_type handle() const noexcept { return h_; }

private:
  handle_type h_{}; // the owned frame; null when empty, moved from or released
};

namespace detail {
template <class T>
task<T> task_promise<T>::get_return_object() noexcept {
  return task<T>{std::coroutine_handle<task_promise<T>>::from_promise(*this)};
}
inline task<void> task_promise<void>::get_return_object() noexcept {
  return task<void>{std::coroutine_handle<task_promise<void>>::from_promise(*this)};
}
} // namespace detail

} // namespace vtr
