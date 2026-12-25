// Tasks that start one after another, as many as it takes, and end together:
//
//   task<void> serve_all(shop& shop, exec::open_scope& scope) {
//     while (auto customer = co_await shop.next(scope.token()))
//       scope.start(serve(std::move(*customer), scope.token()));
//   }
//   co_await exec::with_scope([&](exec::open_scope& scope) { return serve_all(shop, scope); });
//
// `with_scope(call)` opens a scope, calls `call(scope)` and goes on when all that was started
// in it has ended. `call` starts the tasks itself and returns nothing, or it returns a task
// that goes on starting them; what that task returns, the await gives.
//
// The first failure, whether of `call`, of its task or of one that was started, asks the others to
// stop through the scope's token. When all have ended it is thrown from the await; later
// ones are dropped (decision 0096 item 16). So a task that loops for ever is no trouble as long
// as it listens to the token, and nothing is left running behind the await.
//
// With the program's own token in front, `with_scope(stop, call)`, the scope's token follows
// it. A scope that was stopped, by it or by `cancel()`, ends normally: the tasks say in their
// results what they did not do.
//
// Where the number of tasks is known, vtr::when_all and exec::when_all also give their
// results.
//
// Allocates one frame around each task, beside the task's own, from the default pool or from
// the memory that `start(std::allocator_arg, frames, task)` names; the same around the task
// that `call` returned (`with_scope(std::allocator_arg, frames, stop, call)`). It needs no
// executor: the tasks run inline until they suspend, and whoever resumes the last one to end
// resumes the parent.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/coro/join.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::exec {

class open_scope;

namespace detail {

// The coroutine around one task in a scope, which owns the task. Its frame is in the scope's
// list until the task has ended; then it takes itself out and frees itself.
struct scoped_task {
  // Where the frame lies in the scope's list, and how it ends.
  struct promise_type : ::vtr::detail::frame_allocation {
    // The scope's address plus async_join_tag, where a walk reads a header's continuation
    // (vtr/coro/async_frame.hpp); set by the scope before the task starts.
    unsigned char* join = nullptr;
    promise_type* next = nullptr;
    promise_type** link = nullptr; // what points here: the scope's first or another's next

    [[nodiscard]] open_scope& scope() const noexcept;
    void take_out() noexcept {
      *link = next;
      if (next)
        next->link = link;
    }
    scoped_task get_return_object() noexcept { return {this}; }
    std::suspend_always initial_suspend() noexcept { return {}; }
    // Out of the list, away, and the last one resumes the parent.
    struct final_awaiter {
      bool await_ready() noexcept { return false; }
      inline std::coroutine_handle<>
      await_suspend(std::coroutine_handle<promise_type> self) noexcept;
      void await_resume() noexcept {}
    };
    final_awaiter final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    // The body awaits through scoped_awaiter, which cannot throw, and no sink throws.
    [[noreturn]] void unhandled_exception() noexcept {
      vtr::panic("exception escaped a scope's frame");
    }
  };
  promise_type* promise; // the scope takes it at once
};
static_assert(offsetof(scoped_task::promise_type, join) == offsetof(async_frame, continuation));
static_assert(alignof(scoped_task::promise_type) <= 2 * sizeof(void*));

// What becomes of a started task: nothing but its end.
struct started_sink {
  void operator()(open_scope& scope, ::vtr::detail::task_promise<void>& left) const noexcept;
};
// The task that the call returned: its result goes to its place.
template <class T>
struct answer_sink {
  std::optional<value_or_nothing<T>>* place;
  void operator()(open_scope& scope, ::vtr::detail::task_promise<T>& left) const noexcept;
};

} // namespace detail

// A scope while it is open: `call` and its task get it from with_scope and start tasks in it.
// The reference is good until the await goes on, so for every task in the scope.
class open_scope : join_state {
public:
  explicit open_scope(io::cancel_token stop) noexcept : join_state{{1, {}}, {}}, source_(stop) {}
  open_scope(const open_scope&) = delete;
  open_scope& operator=(const open_scope&) = delete;
  // Destroys what still runs, the task started last first.
  ~open_scope() {
    while (first_) {
      detail::scoped_task::promise_type& one = *first_;
      one.take_out(); // first: one that ends meanwhile looks at the list
      std::coroutine_handle<detail::scoped_task::promise_type>::from_promise(one).destroy();
    }
  }

  // Starts a task: it runs now, until it waits for something.
  // Throws: out_of_space when the frame around it is refused; the task is then destroyed
  // unstarted, and thrown on from the call or its task this ends the scope.
  void start(task<void> work) {
    const detail::scoped_task made = run_one(std::move(work), detail::started_sink{});
    ++live_;
    begin(made);
  }
  // The same, with that frame from `frames`, as a coroutine's (vtr/coro/frame.hpp).
  template <class Frames>
  void start(std::allocator_arg_t, Frames& frames, task<void> work) {
    const detail::scoped_task made =
        run_one(std::allocator_arg, frames, std::move(work), detail::started_sink{});
    ++live_;
    begin(made);
  }

  // Asks the tasks in the scope to stop: hand it to all that should.
  [[nodiscard]] io::cancel_token token() noexcept { return source_.token(); }
  void cancel() noexcept { source_.source().request_cancel(); }
  // The tasks that `start` started and that have not ended.
  [[nodiscard]] std::size_t live() const noexcept { return live_; }

private:
  friend struct detail::scoped_task::promise_type;
  friend struct detail::started_sink;
  template <class T>
  friend struct detail::answer_sink;
  template <class Call, class T, class... Front>
  friend class scope_awaiter;

  // How the frame around a task awaits it, to go on with the scope. What the task left stays
  // in its promise.
  template <class T>
  struct scoped_awaiter {
    std::coroutine_handle<::vtr::detail::task_promise<T>> work; // the coroutine's parameter's
    bool await_ready() noexcept { return false; }
    std::coroutine_handle<>
    await_suspend(std::coroutine_handle<detail::scoped_task::promise_type> around) noexcept {
      work.promise().continuation = around;
      return work;
    }
    // The frame around the task is its continuation, so the awaiter holds only the task's.
    open_scope& await_resume() noexcept {
      return std::coroutine_handle<detail::scoped_task::promise_type>::from_address(
                 work.promise().continuation.address())
          .promise()
          .scope();
    }
  };
  // The end of a task, given the scope in one expression: named, it would lie in the frame.
  template <class T, class Sink>
  static void hand_over(open_scope& scope, Sink& sink, task<T>& ended) noexcept {
    sink(scope, ended.handle().promise());
  }
  // The coroutine around one task, its frame from the default pool or from `frames`.
  template <class T, class Sink>
  static detail::scoped_task run_one(task<T> work, Sink sink) {
    VTR_ASSERT(work.valid() && !work.done());
    hand_over(co_await scoped_awaiter<T>{work.handle()}, sink, work);
  }
  template <class Frames, class T, class Sink>
  static detail::scoped_task run_one(std::allocator_arg_t, Frames& /*frames*/, task<T> work,
                                     Sink sink) {
    VTR_ASSERT(work.valid() && !work.done());
    hand_over(co_await scoped_awaiter<T>{work.handle()}, sink, work);
  }

  void begin(detail::scoped_task made) noexcept {
    detail::scoped_task::promise_type& one = *made.promise;
    one.join = reinterpret_cast<unsigned char*>(static_cast<join_state*>(this)) + async_join_tag;
    one.next = first_;
    one.link = &first_;
    if (first_)
      first_->link = &one.next;
    first_ = &one;
    ++remaining;
    std::coroutine_handle<detail::scoped_task::promise_type>::from_promise(one).resume();
  }
  // A failure: the first is kept, and all are asked to stop.
  void fail(std::exception_ptr& escaped) noexcept {
    keep(escaped);
    cancel();
  }

  io::linked_cancel_source source_;
  detail::scoped_task::promise_type* first_ = nullptr; // the task started last
  std::size_t live_ = 0;
};

namespace detail {

inline open_scope& scoped_task::promise_type::scope() const noexcept {
  return static_cast<open_scope&>(*reinterpret_cast<join_state*>(join - async_join_tag));
}
inline std::coroutine_handle<> scoped_task::promise_type::final_awaiter::await_suspend(
    std::coroutine_handle<promise_type> self) noexcept {
  open_scope& scope = self.promise().scope();
  self.promise().take_out();
  self.destroy();
  if (--scope.remaining == 0)
    return scope.parent;
  return std::noop_coroutine();
}
inline void started_sink::operator()(open_scope& scope,
                                     ::vtr::detail::task_promise<void>& left) const noexcept {
  --scope.live_;
  if (left.failure) [[unlikely]]
    scope.fail(left.failure);
}
template <class T>
void answer_sink<T>::operator()(open_scope& scope,
                                ::vtr::detail::task_promise<T>& left) const noexcept {
  if (left.failure) [[unlikely]]
    scope.fail(left.failure);
  else if constexpr (std::is_void_v<T>)
    place->emplace();
  else
    place->emplace(left.take());
}

// What a call gives for a scope, without the task around it; no type when it is neither
// nothing nor a task.
template <class Given>
struct scope_result {};
template <>
struct scope_result<void> {
  using type = void;
};
template <class T>
struct scope_result<task<T>> {
  using type = T;
};
template <class Call>
using scope_result_t = typename scope_result<std::invoke_result_t<Call&, open_scope&>>::type;

template <class Call>
concept scope_call = std::invocable<Call&, open_scope&> && requires {
  typename scope_result<std::invoke_result_t<Call&, open_scope&>>::type;
};

} // namespace detail

// What with_scope returns: awaited once, at once. `Front` is std::allocator_arg_t and the
// memory for the frame around the call's task, or nothing.
template <class Call, class T, class... Front>
class [[nodiscard]] scope_awaiter {
public:
  template <class Given>
  scope_awaiter(io::cancel_token stop, Given&& call, Front&... front)
      : call_(std::forward<Given>(call)), front_(front...), scope_(stop) {}
  scope_awaiter(const scope_awaiter&) = delete;
  scope_awaiter& operator=(const scope_awaiter&) = delete;

  bool await_ready() const noexcept { return false; }
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    static_assert(is_async_frame_promise<P>,
                  "exec::with_scope is awaited from a coroutine whose promise derives first "
                  "from vtr::async_frame (vtr/coro/async_frame.hpp)");
    return open(parent);
  }
  // Throws: the scope's first failure.
  T await_resume() {
    if (scope_.failure) [[unlikely]]
      ::vtr::detail::rethrow_kept(scope_.failure);
    if constexpr (!std::is_void_v<T>)
      return std::move(*result_);
  }

private:
  // Calls the call. False when all has ended by then. Not inlined: a handler in a
  // coroutine's frame fails on Windows (decision 0210 item 9).
  [[gnu::noinline]] bool open(std::coroutine_handle<> parent) noexcept {
    scope_.parent = parent;
    try {
      if constexpr (std::is_void_v<std::invoke_result_t<Call&, open_scope&>>) {
        call_(scope_);
      } else {
        std::apply(
            [&](Front&... front) {
              scope_.begin(
                  open_scope::run_one(front..., call_(scope_), detail::answer_sink<T>{&result_}));
            },
            front_);
      }
    } catch (...) {
      std::exception_ptr thrown = std::current_exception();
      scope_.fail(thrown);
    }
    return --scope_.remaining != 0;
  }

  Call call_; // kept: a task that it returned may use what it captured
  [[no_unique_address]] std::tuple<Front&...> front_;
  std::optional<value_or_nothing<T>> result_;
  open_scope scope_; // last: its tasks use all the others
};

// Await it at once. `call` is moved into the await, called once there, and lives until the
// scope has ended, so its captures do too; it is no coroutine itself.
// Destroying the coroutine that awaits it destroys the tasks that have not ended, the last
// one first; none of them may do it. Throws: the scope's first failure, once all have ended;
// out_of_space among them.
template <detail::scope_call Call>
auto with_scope(Call&& call) {
  return scope_awaiter<std::decay_t<Call>, detail::scope_result_t<Call>>(io::cancel_token{},
                                                                         std::forward<Call>(call));
}
// The same, and `stop`, the program's own token, ends the scope too.
template <detail::scope_call Call>
auto with_scope(io::cancel_token stop, Call&& call) {
  return scope_awaiter<std::decay_t<Call>, detail::scope_result_t<Call>>(stop,
                                                                         std::forward<Call>(call));
}
// The same, with the frame around the call's task from `frames`, as a coroutine's
// (vtr/coro/frame.hpp). A started task's comes from where `start` says.
template <class Frames, detail::scope_call Call>
auto with_scope(std::allocator_arg_t, Frames& frames, io::cancel_token stop, Call&& call) {
  return scope_awaiter<std::decay_t<Call>, detail::scope_result_t<Call>, const std::allocator_arg_t,
                       Frames>(stop, std::forward<Call>(call), std::allocator_arg, frames);
}

} // namespace vtr::exec
