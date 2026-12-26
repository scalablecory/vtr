// Waits for something that calls back (decision 0252 item 14):
//
//   const int cents = co_await vtr::callback<int>(
//       [&](auto done) { shop.ask_price([done](int answer) { done(answer); }); });
//
// `begin(done)` is called once, at once, and starts whatever will call back. Then the
// coroutine waits for `done(value)`, which gives the await its value, or
// `done.fail(connection_failure(errc::timed_out))`, which the await throws. The coroutine
// goes on inside that call. A call within `begin` is an answer too: nothing is suspended.
//
// `done` is one word of 64 bits that may be copied freely and kept for any time. The first
// call counts. A second one, and one that comes when the coroutine is no longer there, does
// nothing: `done` is no pointer but a number in a table of this thread, and a number is not
// used twice. So it is called on the coroutine's own thread (core), never by another one and
// not by an interrupt handler.
//
// `begin` may return a call that takes it back, `return [&, id]() noexcept {
// loop.cancel(id); };`. It runs, once, if the wait ends without an answer: the coroutine was
// destroyed. (With exec::callback, vtr/exec/callback.hpp, also when it was asked to stop.)
// What the source still holds after that is the program's to know: a late `done` is
// harmless, but not a late write into memory that the awaiting frame lent. So lend such
// memory only to a source that lets go of it in that call.
//
// Allocates: nothing for the first 32 callbacks awaited at once on a thread. When there are
// more than ever before, the table grows, from the default pool.
// Throws, from the await: what `done.fail` was given; what making a T from the arguments of
// `done(...)` throws (`done` itself throws nothing); what `begin` throws; `out_of_space`
// (`no_space`), with `begin` not called, when the table cannot grow.
#pragma once

#include <atomic>
#include <concepts>
#include <coroutine>
#include <cstdint>
#include <exception>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/join.hpp>

namespace vtr {

namespace detail {

// A wait's number in the thread's table: its place, and how often that has been used.
struct wait_number {
  std::uint32_t place = 0;
  std::uint32_t turn = 0; // 0: no wait
};
// Lists `wait` until take_wait. Throws: out_of_space (no_space) when the table cannot grow.
wait_number list_wait(void* wait);
// The wait of that number, which is no longer listed after this; null when it is not.
void* take_wait(wait_number number) noexcept;
// The first wait listed at `place` or behind it, and `place` set behind that one; null when
// there is none.
void* next_wait(std::uint32_t& place) noexcept;

// What a source gave in the place of a value. A kind is kept by its parts, so that nothing
// is allocated and it is thrown in the awaiting task.
struct kept_failure {
  void (*raise)(const kept_failure&) = nullptr; // throws; null: no failure
  const error_domain* domain = nullptr;
  std::exception_ptr other{};
  errc code{};
  std::uint16_t detail = 0;

  template <failure_kind Kind>
  void keep(const Kind& what) noexcept {
    domain = what.domain();
    code = what.code();
    detail = what.detail();
    raise = &raise_kind<Kind>;
  }
  void keep(std::exception_ptr what) noexcept {
    other = std::move(what);
    raise = &raise_other;
  }
  template <failure_kind Kind>
  [[gnu::cold, gnu::noinline]] static void raise_kind(const kept_failure& kept) {
    throw Kind(kept.code, kept.domain, kept.detail);
  }
  [[gnu::cold, gnu::noinline]] static void raise_other(const kept_failure& kept) {
    std::rethrow_exception(kept.other);
  }
};

// The front of every wait on the table, whatever it waits for.
struct callback_front {
  void (*answered)(callback_front&) noexcept; // called once the answer is here
  // Who goes on: null until the await, and once nobody shall. (exec::callback has a use of
  // its own for it.)
  std::coroutine_handle<> waiter{};
};
inline void resume_waiter(callback_front& wait) noexcept {
  if (wait.waiter)
    wait.waiter.resume();
}
// What an answer to a `callback` calls: resume_waiter, until a program calls start_in
// (start_in.hpp), which needs to know what runs. One for all threads.
extern std::atomic<void (*)(callback_front&) noexcept> resume_by;

// Where an answer goes until the coroutine takes it.
template <class T>
struct callback_answer : callback_front {
  std::optional<value_or_nothing<T>> value;
  kept_failure failure;

  explicit callback_answer(void (*call)(callback_front&) noexcept) noexcept
      : callback_front{call} {}
  // The wait is off the table already, so a T that cannot be made is an answer too: the
  // coroutine would wait for ever if only the source heard of it.
  template <class... Value>
  void set(Value&&... from) noexcept {
    if constexpr (std::is_nothrow_constructible_v<value_or_nothing<T>, Value&&...>) {
      value.emplace(std::forward<Value>(from)...);
    } else {
      try {
        value.emplace(std::forward<Value>(from)...);
      } catch (...) {
        failure.keep(std::current_exception());
      }
    }
  }
  [[nodiscard]] bool here() const noexcept { return value.has_value() || failure.raise; }
  T take() {
    if (failure.raise) [[unlikely]]
      failure.raise(failure);
    if constexpr (!std::is_void_v<T>)
      return std::move(*value);
  }
};

// `done()` answers only a wait for nothing: for a T it would be a T{} that nobody meant.
template <class T, class... Value>
concept answers = std::is_void_v<T> == (sizeof...(Value) == 0) &&
                  std::is_constructible_v<value_or_nothing<T>, Value&&...>;

} // namespace detail

// What `begin` gets.
template <class T>
class callback_done {
public:
  // The answer: anything a T can be made from. What making it throws, the await throws.
  template <class... Value>
    requires detail::answers<T, Value...>
  void operator()(Value&&... value) const noexcept {
    if (auto* to = static_cast<detail::callback_answer<T>*>(detail::take_wait(number_))) {
      to->set(std::forward<Value>(value)...);
      to->answered(*to);
    }
  }
  // No answer, and why: one of vtr's kinds, or any exception.
  template <class Failure>
    requires(failure_kind<Failure> || std::same_as<Failure, std::exception_ptr>)
  void fail(Failure why) const noexcept {
    if (auto* to = static_cast<detail::callback_answer<T>*>(detail::take_wait(number_))) {
      to->failure.keep(std::move(why));
      to->answered(*to);
    }
  }

  explicit callback_done(detail::wait_number number) noexcept : number_(number) {}

private:
  detail::wait_number number_;
};
static_assert(sizeof(callback_done<int>) == 8 && std::is_trivially_copyable_v<callback_done<int>>);

namespace detail {

// A call that takes a question back: it throws nothing, and is kept without a step that could
// (one returned by value is not moved), since the source has been asked by then.
template <class Returned, class Undo = std::remove_cvref_t<Returned>>
concept takes_back =
    std::is_nothrow_invocable_v<Undo&> &&
    (std::is_object_v<Returned> || std::is_nothrow_constructible_v<Undo, Returned>);

} // namespace detail

// `begin` takes the callback_done of a T, and returns nothing or the call that takes it back.
template <class Begin, class T>
concept begins_callback = std::invocable<Begin&, callback_done<T>> &&
                          (std::is_void_v<std::invoke_result_t<Begin&, callback_done<T>>> ||
                           detail::takes_back<std::invoke_result_t<Begin&, callback_done<T>>>);

namespace detail {

// What `begin` returned, made in its place.
template <class Undo>
struct kept_undo {
  Undo call;
  template <class Begin, class Done>
  kept_undo(Begin& begin, Done done) : call(begin(done)) {}
};

// A wait from `begin` to the answer, for callback and exec::callback. `Undo` is what `begin`
// returns, or void.
template <class T, class Undo>
class callback_wait : protected callback_answer<T> {
public:
  callback_wait(const callback_wait&) = delete;
  callback_wait& operator=(const callback_wait&) = delete;

protected:
  using callback_answer<T>::callback_answer;
  ~callback_wait() { give_up(); }

  template <class Begin>
  void ask(Begin& begin) {
    number_ = list_wait(static_cast<callback_answer<T>*>(this));
    if constexpr (std::is_void_v<Undo>)
      begin(callback_done<T>(number_));
    else
      undo_.emplace(begin, callback_done<T>(number_));
  }
  // Ends a wait that has no answer yet; false when there is one, or nothing was asked.
  bool give_up() noexcept {
    if (!take_wait(std::exchange(number_, {})))
      return false;
    if constexpr (!std::is_void_v<Undo>)
      if (undo_)
        undo_->call();
    return true;
  }

private:
  wait_number number_{};
  [[no_unique_address]] std::conditional_t<
      std::is_void_v<Undo>, nothing, std::optional<kept_undo<value_or_nothing<Undo>>>> undo_{};
};

template <class T, class Begin>
using undo_of = std::remove_cvref_t<std::invoke_result_t<Begin&, callback_done<T>>>;

} // namespace detail

// What `callback` returns: awaited once, at once.
template <class T, class Undo>
class [[nodiscard]] callback_awaiter : detail::callback_wait<T, Undo> {
public:
  template <class Begin>
  explicit callback_awaiter(Begin& begin)
      : detail::callback_wait<T, Undo>(detail::resume_by.load(std::memory_order_relaxed)) {
    this->ask(begin);
  }

  bool await_ready() const noexcept { return this->here(); }
  template <class P>
  void await_suspend(std::coroutine_handle<P> waiter) noexcept {
    // A coroutine of another kind has no header by which the chain of those that wait for it
    // could be followed (async_frame.hpp), so it is no part of a task that start_in started.
    if constexpr (!is_async_frame_promise<P>)
      this->answered = &detail::resume_waiter;
    this->waiter = waiter;
  }
  // Throws: what `done.fail` was given, or what making the T threw.
  T await_resume() { return this->take(); }
};

// The header comment. Await it at once; `begin` is called here, and not kept.
template <class T = void, begins_callback<T> Begin>
callback_awaiter<T, detail::undo_of<T, Begin>> callback(Begin&& begin) {
  return callback_awaiter<T, detail::undo_of<T, Begin>>(begin);
}

} // namespace vtr
