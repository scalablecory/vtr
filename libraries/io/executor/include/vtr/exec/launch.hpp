// A whole program in one call (decision 0252 item 12):
//
//   task<int> fly(exec::executor& ex);
//   int main() { return exec::run(fly); }          // this_machine.hpp: Linux and Windows
//
//   task<void> serve(exec::executor& ex, uring::ring& ring);
//   exec::run(ring, serve);                        // a machine that the program names
//
// `run` makes an executor on the machine's clock, calls `launch(ex)` or `launch(ex, machine)`
// and drives the machine until all has ended: the task that launch returned, then what it
// spawned and left. So a program that spawned a service that never ends does not return from
// it; start that in exec::with_scope, which stops it with the rest. It gives what the task
// returned.
//
// It hides no failure. What launch or its task throws is thrown from here, when nothing else
// runs any more. If something that was spawned still runs then, nobody can stop it, and
// waiting could take for ever: the program ends at once, with a panic that says what was
// thrown and how many tasks were left.
//
// The other `run`s (event_loop.hpp, run.hpp) take an executor that the program made and a
// task. They return when that task has ended, whatever still runs, and an exception that
// leaves it ends the program. They are for a program that has other things to do with its
// executor than to run one task on it.
//
// A machine has `poll()` and `wait(deadline)` (io::blocking_event_source), and `now()`,
// which its deadlines are on: a board's, or sim::world for a test. Nothing is allocated.
#pragma once

#include <concepts>
#include <cstddef>
#include <exception>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::exec {

namespace detail {

// What launch is called with: the machine too, if it takes one.
template <class Launch, class Machine>
concept launches =
    std::invocable<Launch&, executor&> || std::invocable<Launch&, executor&, Machine&>;

template <class Launch, class Machine>
decltype(auto) call_launch(Launch& launch, executor& ex, Machine& machine) {
  if constexpr (std::invocable<Launch&, executor&, Machine&>)
    return launch(ex, machine);
  else
    return launch(ex);
}

// Whether something that was started still runs: a spawned task or, of what the executor
// does not count (vtr::start_detached), whatever sleeps or is due.
inline bool still_busy(const executor& ex) noexcept {
  return ex.stats().live_tasks != 0 || ex.has_ready() || ex.armed_timers() != 0;
}

// Ends the program with the exception's text and the number of tasks that nobody can stop.
[[noreturn, gnu::cold, gnu::noinline]] inline void left_running(const std::exception_ptr& failure,
                                                                std::size_t tasks) noexcept {
  char text[256];
  std::size_t at = 0;
  const auto append = [&](const char* part, std::size_t most) noexcept {
    for (; *part != '\0' && most != 0 && at + 1 < sizeof text; --most)
      text[at++] = *part++;
  };
  append("exec::run: the program threw \"", sizeof text);
  try {
    std::rethrow_exception(failure);
  } catch (const std::exception& thrown) {
    append(thrown.what(), 80); // so that the rest has room
  } catch (...) {
    append("something that is no std::exception", sizeof text);
  }
  append("\", and ", sizeof text);
  char digits[24];
  char* first = digits + sizeof digits - 1;
  *first = '\0';
  do
    *--first = static_cast<char>('0' + tasks % 10);
  while ((tasks /= 10) != 0);
  append(first, sizeof text);
  append(" spawned task(s) still run that nobody can stop: start them in exec::with_scope",
         sizeof text);
  text[at] = '\0';
  vtr::panic(text);
}

// What run gives, by what launch returned: nothing, or a task.
template <class Given>
struct program_result {};
template <>
struct program_result<void> {
  using type = void;
};
template <class T>
struct program_result<task<T>> {
  using type = T;
};

template <class Machine, class Clock, class Launch>
auto run_program(Machine& machine, Clock& clock, Launch& launch) {
  using given = decltype(call_launch(launch, std::declval<executor&>(), machine));
  static_assert(
      requires { typename program_result<given>::type; },
      "exec::run: launch returns a task, or nothing");
  constexpr bool a_task = !std::is_void_v<given>;
  executor ex(clock);
  std::conditional_t<a_task, std::optional<given>, int> work{};
  std::exception_ptr failure;
  try {
    if constexpr (a_task)
      work.emplace(call_launch(launch, ex, machine));
    else
      call_launch(launch, ex, machine);
  } catch (...) {
    failure = std::current_exception();
  }
  if constexpr (a_task) {
    if (work) {
      work->handle().resume();
      event_loop(ex, [&] { return work->done(); }, machine);
      failure = std::exchange(work->handle().promise().failure, nullptr);
    }
  }
  if (failure) {
    if (still_busy(ex))
      left_running(failure, ex.stats().live_tasks);
    std::rethrow_exception(std::move(failure)); // NOLINT(performance-move-const-arg)
  }
  event_loop(ex, [&] { return !still_busy(ex); }, machine);
  if constexpr (a_task)
    if constexpr (!std::is_void_v<typename program_result<given>::type>)
      return work->handle().promise().take();
}

} // namespace detail

// Throws: what launch and its task throw (the header comment).
template <io::blocking_event_source Machine, class Launch>
  requires(time::clock<Machine> && detail::launches<Launch, Machine>)
auto run(Machine& machine, Launch&& launch) {
  return detail::run_program(machine, machine, launch);
}

} // namespace vtr::exec
