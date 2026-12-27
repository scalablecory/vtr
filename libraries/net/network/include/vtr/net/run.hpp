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
//
// A coroutine that was let go with vtr::start_detached is nobody's: `run` waits for it for a while
// at most. What it refers to, the network and its executor too, must live as long as it does, so
// spawn what uses the network. When one still sleeps at the end, a network that has `tell(line)`
// says so.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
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

// What a network's destructor does first, while its loop still works: a coroutine that nobody
// counts (vtr::start_detached) may wait for an operation that is ending, and goes on with the
// loop afterwards. Runs `source` and the loop until `under_way()` is false and nothing is due,
// for `leave_within` at most: an operation on a stream that is still open does not end.
template <class Source, std::predicate UnderWay>
void let_go(exec::executor& loop, Source& source, UnderWay under_way) noexcept {
  const auto waits = [&](std::size_t own_timers) {
    return under_way() || loop.has_ready() || loop.armed_timers() > own_timers;
  };
  if (!waits(0))
    return;
  io::cancel_source late;
  const exec::executor::deadline limit(loop, late, loop.now() + leave_within);
  exec::event_loop(loop, [&] { return late.requested() || !waits(1); }, source);
}

// Ends the program with the text of what it threw (exec::run's left_running, whose panic names
// exec::run).
[[noreturn, gnu::cold, gnu::noinline]] inline void
left_running(const std::exception_ptr& failure) noexcept {
  char text[256];
  std::size_t at = 0;
  const auto append = [&](const char* part, std::size_t most) noexcept {
    for (; *part != '\0' && most != 0 && at + 1 < sizeof text; --most)
      text[at++] = *part++;
  };
  append("net::run: the program threw \"", sizeof text);
  try {
    std::rethrow_exception(failure);
  } catch (const std::exception& thrown) {
    append(thrown.what(), 80); // so that the rest has room
  } catch (...) {
    append("something that is no std::exception", sizeof text);
  }
  append("\" while a task that it had spawned still ran, and nobody can stop that: start it in "
         "exec::with_scope",
         sizeof text);
  text[at] = '\0';
  vtr::panic(text);
}

// A network that does something of its own beside the program, as asking for its address: `run`
// calls start() before the program, and leave() when the program and all that it spawned have
// ended; has_left() is then soon true, whatever the other end of the cable does. What the
// network does is no task that executor::spawn started, so those that are left are the program's.
template <class Network>
concept works_beside = requires(Network& net, const Network& looked_at) {
  net.start();
  { net.leave() } noexcept -> std::same_as<void>;
  { looked_at.has_left() } noexcept -> std::same_as<bool>;
};

// Such a network whose machine has timers of its own, which go on when the network has left: it
// says so with `static constexpr bool keeps_timers = true`. Its `run` cannot tell a sleeping
// coroutine that nobody counts from them, so it neither waits for one nor tells of it.
template <class Network>
concept keeps_timers = works_beside<Network> && Network::keeps_timers;

// How long after its program such a network's `run` returns at the latest, if the network has
// left by then: a coroutine that nobody counts (vtr::start_detached) and that still sleeps goes on
// in the next run, if there is one. Whoever is waited for is spawned.
inline constexpr time::duration network_leaves_within = time::seconds(10);

// Whether something of the program's is under way, beside `own_timers` timers. In a network that
// works too the loop is never still, and only what was spawned is seen.
template <class Network>
bool program_busy(const exec::executor& loop, std::size_t own_timers = 0) noexcept {
  if constexpr (works_beside<Network>)
    return loop.stats().live_tasks != 0;
  else
    return still_busy(loop, own_timers);
}

// The network ends what it does itself.
template <class Network>
void leave(Network& net) noexcept {
  if constexpr (works_beside<Network>) {
    net.leave();
    exec::event_loop(net.loop(), [&] { return net.has_left(); }, net);
  }
}

// The network has left and has no timer any more: those that are set are of coroutines that nobody
// waits for. That is well for one that only blinks a lamp, and nobody can tell it from others.
template <class Network>
void tell_of_sleepers(Network& net) noexcept {
  if constexpr (!keeps_timers<Network> && requires { net.tell(std::string_view()); })
    if (net.loop().armed_timers() != 0)
      net.tell("net::run: a task that nobody waits for (vtr::start_detached) still sleeps; what it "
               "uses, this network too, must live as long as it does");
}

} // namespace detail

// Throws: what `launch` and its task throw, and what the network's own start throws, before
// `launch` is called.
template <network Network, std::invocable<Network&> Launch>
auto run(Network& net, Launch&& launch) {
  using given = std::invoke_result_t<Launch&, Network&>;
  static_assert(
      requires { typename detail::task_result<given>::type; },
      "net::run: launch(net) returns a vtr::task");
  using result = typename detail::task_result<given>::type;
  exec::executor& loop = net.loop();
  if constexpr (detail::works_beside<Network>)
    net.start();
  std::optional<given> work;
  std::exception_ptr failure;
  try {
    work.emplace(launch(net));
  } catch (...) { // it may have spawned before
    failure = std::current_exception();
  }
  if (work) {
    work->handle().resume();
    exec::event_loop(loop, [&] { return work->done(); }, net);
    failure = std::exchange(work->handle().promise().failure, nullptr);
  }
  if (failure) {
    {
      io::cancel_source late;
      const exec::executor::deadline limit(loop, late, loop.now() + detail::leave_within);
      exec::event_loop(
          loop, [&] { return late.requested() || !detail::program_busy<Network>(loop, 1); }, net);
    }
    if (detail::program_busy<Network>(loop))
      detail::left_running(failure);
    detail::leave(net);
    if constexpr (detail::works_beside<Network>)
      detail::tell_of_sleepers(net);
    std::rethrow_exception(std::move(failure)); // NOLINT(performance-move-const-arg)
  }
  if constexpr (detail::works_beside<Network>) {
    exec::event_loop(loop, [&] { return !detail::program_busy<Network>(loop); }, net);
    const time::instant until = loop.now() + detail::network_leaves_within;
    detail::leave(net);
    if constexpr (detail::keeps_timers<Network>) {
      exec::event_loop(loop, [&] { return !loop.has_ready() || loop.now() >= until; }, net);
    } else {
      io::cancel_source late;
      const exec::executor::deadline limit(loop, late, until);
      exec::event_loop(loop, [&] { return late.requested() || !detail::still_busy(loop, 1); }, net);
    }
    detail::tell_of_sleepers(net);
  } else {
    exec::event_loop(loop, [&] { return !detail::still_busy(loop); }, net);
  }
  if constexpr (!std::is_void_v<result>)
    return work->handle().promise().take();
}

namespace detail {

template <class T, class N>
inline constexpr bool part_of =
    requires { typename T::lives_on_network; } || std::same_as<T, exec::executor> ||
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
template <class T, std::size_t Extent, class N>
struct needs<std::span<T, Extent>, N> : needs<T, N> {};
template <class T, class N>
struct needs<task<T>, N> : std::true_type {}; // whatever it gives, it has not run yet
template <template <class...> class Holder, class... Ts, class N>
struct needs<Holder<Ts...>, N>
    : std::bool_constant<part_of<Holder<Ts...>, N> || (needs<Ts, N>::value || ...)> {};

} // namespace detail

// Whether a T cannot be used once the network N is gone: a stream, listener, socket or
// resolver of it, the network or its loop, a task, a pointer or reference to one, or a template
// over types of which one is (std::optional, std::vector, std::unique_ptr, tls::secure_stream).
// Any other class of a library that needs its network says so with a member type, as
// web::client, web::answer and exec::task_scope do:
//
//   using lives_on_network = void;
//
// It sees types and not what is in them. A struct or a lambda with such a member, and a
// std::function or std::any that holds one, pass: what leaves the program in them is as dead.
// So do a std::string_view into an answer, a socket that the program made on the port or ring
// below the network, a pointer to that port or ring, and a source of sockets or of chance.
template <class T, network N>
inline constexpr bool needs_network = detail::needs<T, N>::value;

// run() on a Network that is made here and gone at the return: what each system's own
// `net::run(launch)` calls. The program therefore may not return a part of that network.
// Throws: as Network's constructor; what launch and its task throw.
template <network Network, std::invocable<Network&> Launch>
auto run_on(Launch&& launch) {
  using given = std::invoke_result_t<Launch&, Network&>;
  if constexpr (requires { typename detail::task_result<given>::type; })
    static_assert(
        !needs_network<typename detail::task_result<given>::type, Network>,
        "net::run: the network is gone when this returns, and what the program gives back "
        "still needs it: a stream, listener, socket or resolver, or an answer whose body "
        "is still to come. Return what you read from it, as "
        "std::string(co_await page.text()), or make the network yourself and call "
        "net::run(net, launch)");
  Network net;
  return run(net, std::forward<Launch>(launch));
}

} // namespace vtr::net
