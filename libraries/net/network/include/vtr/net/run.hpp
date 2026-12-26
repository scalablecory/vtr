// Runs a program on a network that it has made (decision 0261, A):
//
//   net::run(net, [&](auto& net) { return report(net); });
//
// `launch(net)` returns a task. `run` drives the network until that has ended, and then until
// what it spawned and left has ended too, and gives what the task returned. What launch or its
// task throws is thrown from here, so one `catch (const vtr::failure&)` in `main` is enough.
//
// It is exec::run (vtr/exec/launch.hpp) for a network, which has an executor already: a
// program that spawned a service that never ends does not return from it, and one that throws
// while such a service runs ends with a panic, because nobody could stop it. Start those in
// exec::with_scope, which stops them with the rest.
#pragma once

#include <concepts>
#include <cstddef>
#include <exception>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

namespace detail {

template <class T>
struct task_result;
template <class T>
struct task_result<task<T>> {
  using type = T;
};

// How long a program that threw waits for what it left. A connection that was closed is gone
// at the loop's next turn; what still runs then does not end by itself.
inline constexpr time::duration leave_within = time::seconds(1);

// Whether something that was started on `loop` still runs, beside `own_timers` timers.
inline bool still_busy(const exec::executor& loop, std::size_t own_timers = 0) noexcept {
  return loop.stats().live_tasks != 0 || loop.has_ready() || loop.armed_timers() > own_timers;
}

} // namespace detail

// Throws: what `launch` and its task throw.
template <network Network, std::invocable<Network&> Launch>
auto run(Network& net, Launch&& launch) {
  using given = std::invoke_result_t<Launch&, Network&>;
  static_assert(
      requires { typename detail::task_result<given>::type; },
      "net::run: launch(net) returns a vtr::task");
  using result = typename detail::task_result<given>::type;
  exec::executor& loop = net.loop();
  given work = launch(net);
  work.handle().resume();
  exec::event_loop(loop, [&] { return work.done(); }, net);
  if (std::exception_ptr failure = std::exchange(work.handle().promise().failure, nullptr)) {
    {
      io::cancel_source late;
      const exec::executor::deadline limit(loop, late, loop.now() + detail::leave_within);
      exec::event_loop(loop, [&] { return late.requested() || !detail::still_busy(loop, 1); }, net);
    }
    if (detail::still_busy(loop))
      vtr::panic("net::run: the program threw while a task that it had spawned still ran, and "
                 "nobody can stop that: start it in exec::with_scope");
    std::rethrow_exception(std::move(failure)); // NOLINT(performance-move-const-arg)
  }
  exec::event_loop(loop, [&] { return !detail::still_busy(loop); }, net);
  if constexpr (!std::is_void_v<result>)
    return work.handle().promise().take();
}

} // namespace vtr::net
