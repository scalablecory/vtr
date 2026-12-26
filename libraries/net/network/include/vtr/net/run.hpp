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

#include <array>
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

namespace detail {

template <class T, class N>
inline constexpr bool part_of =
    std::same_as<T, N> || std::same_as<T, typename N::stream_type> ||
    std::same_as<T, typename N::listener_type> || std::same_as<T, typename N::socket_type> ||
    std::same_as<T, typename N::resolver_type>;
template <class T, class N>
struct needs : std::bool_constant<part_of<T, N>> {};
template <class T, class N>
struct needs<const T, N> : needs<T, N> {};
template <class T, class N>
struct needs<T*, N> : needs<T, N> {};
template <class T, class N>
struct needs<T&, N> : needs<T, N> {};
template <class T, std::size_t Size, class N>
struct needs<std::array<T, Size>, N> : needs<T, N> {};
template <template <class...> class Holder, class... Ts, class N>
struct needs<Holder<Ts...>, N>
    : std::bool_constant<part_of<Holder<Ts...>, N> || (needs<Ts, N>::value || ...)> {};

} // namespace detail

// Whether a T cannot be used once the network N is gone: a stream, listener, socket or
// resolver of it, the network itself, a pointer or reference to one, or a template over one
// (std::optional, std::vector, std::unique_ptr, tls::secure_stream, web::client).
//
// It sees types and not what is in them. A struct or a lambda with such a member, and a
// std::function or std::any that holds one, pass: what leaves the program in them is as dead.
template <class T, network N>
inline constexpr bool needs_network = detail::needs<T, N>::value;

// run() on a Network that is made here and gone at the return: what each system's own
// `net::run(launch)` calls. The program therefore may not return a part of that network.
// Throws: as Network's constructor; what launch and its task throw.
template <network Network, std::invocable<Network&> Launch>
auto run_on(Launch&& launch) {
  using given = std::invoke_result_t<Launch&, Network&>;
  if constexpr (requires { typename detail::task_result<given>::type; })
    static_assert(!needs_network<typename detail::task_result<given>::type, Network>,
                  "net::run: the network is gone when this returns, and a stream, listener, "
                  "socket or resolver of it would be used after that: use it in the program, or "
                  "make the network yourself and call net::run(net, launch)");
  Network net;
  return run(net, std::forward<Launch>(launch));
}

} // namespace vtr::net
