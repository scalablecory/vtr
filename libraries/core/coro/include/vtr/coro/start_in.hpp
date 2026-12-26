// Starts a task that waits for vtr::callbacks alone, in a variable of its owner's, which
// gives it up by letting go of it. In a program with an executor use exec::with_scope
// (vtr/exec/with_scope.hpp) and a cancellation token instead.
//
//   class product_page {
//   public:
//     void open(int product) {
//       vtr::start_in(showing_, show(product), [](const std::exception& e) { ... });
//     }
//   private:
//     vtr::task<void> show(int product);
//     vtr::task<void> showing_; // the last member: the task uses the others
//   };
//
// The task runs at once, until its first wait. It is given up when another one is started in
// the variable, when the variable is assigned to, or when it goes with its owner: the calls
// that take its callbacks back run, its locals and frames go, and a later answer does nothing.
//
// It may do so to itself, by opening the next page from its own body or from the handler, or
// by destroying its owner. Then it goes on until its next wait or its end, and is gone when
// it gets there: after such a step it uses nothing that went with its owner.
//
// What it throws goes to the handler, as with vtr::start (start.hpp). Without a handler, and
// when the handler throws, the program ends.
//
// The limit: when it is given up, each of its waits is `co_await vtr::callback(...)`, in the
// task itself or in the vtr::tasks and vtr::when_alls that it waits for. Otherwise the
// program ends with a panic that says so, since something else would go on in a frame that
// is gone. A task that runs to its end may wait for anything.
//
// It belongs to one thread (core): started, answered and given up there. An answer from
// another thread is what it is for any callback (callback.hpp), and giving it up on another
// thread is the same panic.
//
// Allocates two frames, from the default pool. Giving up looks through the callbacks that
// the thread waits for, and each answer through the tasks that wait for the one it resumes.
// Throws: out_of_space when a frame is refused. The task then never ran, and what was in the
// variable stays.
#pragma once

#include <coroutine>
#include <exception>
#include <utility>
#include <vtr/coro/start.hpp>
#include <vtr/coro/task.hpp>

namespace vtr {

namespace detail {

// Destroys the coroutine, at once or, while it runs, when it stops running. Panics when it
// waits for anything but callbacks.
void give_up(std::coroutine_handle<task_promise<void>> work) noexcept;

// The coroutine that the variable owns, through the frame around it.
class given_up_at_end {
public:
  explicit given_up_at_end(task<void> work) noexcept : work_(work.release()) {
    work_.promise().continuation = nullptr; // until it begins
  }
  given_up_at_end(given_up_at_end&& other) noexcept : work_(std::exchange(other.work_, {})) {}
  given_up_at_end& operator=(given_up_at_end&&) = delete;
  ~given_up_at_end() {
    if (work_)
      give_up(work_);
  }
  [[nodiscard]] std::coroutine_handle<task_promise<void>> work() const noexcept { return work_; }

private:
  std::coroutine_handle<task_promise<void>> work_;
};

// The frame that the variable holds. It is not the one that runs, so it can go at any time.
task<void> hold(given_up_at_end held);
// Puts `holder` into `place` and runs what it holds.
void start_held(task<void>& place, task<void> holder,
                std::coroutine_handle<task_promise<void>> work) noexcept;

// Runs the task and tells the handler, which is a part of the run, since it may give it up.
template <class Handler>
task<void> run_and_tell(task<void> work, Handler on_failure) {
  std::exception_ptr failure;
  try {
    co_await std::move(work);
  } catch (...) {
    failure = std::current_exception();
  }
  if (failure)
    tell(on_failure, std::move(failure)); // NOLINT(performance-move-const-arg): detached.hpp
}

} // namespace detail

// The header comment. `work` has not run yet (asserted, as far as it can be seen).
template <failure_handler Handler>
void start_in(task<void>& place, task<void> work, Handler on_failure) {
  VTR_ASSERT(work.valid() && !work.done());
  task<void> run = detail::run_and_tell(std::move(work), std::move(on_failure));
  const auto frame = run.handle();
  detail::start_held(place, detail::hold(detail::given_up_at_end(std::move(run))), frame);
}
inline void start_in(task<void>& place, task<void> work) {
  start_in(place, std::move(work), detail::no_handler{});
}

} // namespace vtr
