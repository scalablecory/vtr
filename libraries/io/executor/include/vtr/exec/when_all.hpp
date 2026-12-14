// Fail-fast join: runs tasks concurrently, as `vtr::when_all` does, and the first task to
// throw requests cancellation on a caller-supplied source (which the tasks were given
// tokens from), as `when_any` does when a task ends. The join completes when every task
// has finished; then the first exception is rethrown (`vtr::when_all`'s rule: later ones
// are released unseen, so it holds at most one of the core's exception slots). A task
// that returns requests nothing. Separate header: code that does not join carries none
// of it; `vtr::when_all` stays source-free for code with no I/O (decision 0096 item 16).
#pragma once

#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::exec {

namespace detail {
// Requests cancellation when destroyed before its task returned: in the unwinding of a
// throw out of the task.
struct cancel_unless_returned {
  io::cancel_source* src;
  bool returned = false; // set once the task's await returned a value
  explicit cancel_unless_returned(io::cancel_source* source) noexcept : src(source) {}
  cancel_unless_returned(const cancel_unless_returned&) = delete;
  cancel_unless_returned& operator=(const cancel_unless_returned&) = delete;
  ~cancel_unless_returned() {
    if (!returned)
      src->request_cancel();
  }
};
template <class T>
task<void> cancel_on_throw(task<T> t, io::cancel_source* src) {
  cancel_unless_returned guard{src};
  (void)co_await std::move(t);
  guard.returned = true;
}
} // namespace detail

// An awaitable task that runs every task and finishes when all have; await it at once
// (`co_await exec::when_all(src, f(src.token()), g(src.token()))`). The source must
// outlive the await. Cancellation is a request: a task that ignores its token runs on,
// and the join waits for it.
// Throws: the first exception a task let escape, once all have finished.
template <class... T>
  requires(sizeof...(T) > 0)
task<void> when_all(io::cancel_source& src, VTR_CORO_AWAIT_ELIDABLE_ARGUMENT task<T>... tasks) {
  co_await vtr::when_all(detail::cancel_on_throw(std::move(tasks), &src)...);
}

} // namespace vtr::exec
