// How a program runs on every core of a system that has threads (vtr/net/every_core.hpp): what
// net-linux and net-windows have in common of net::run_on_every_core. The thread's type is the
// system's to name.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <new>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/detail/doors.hpp>
#include <vtr/net/every_core.hpp>
#include <vtr/net/on_core.hpp>
#include <vtr/net/run.hpp>

namespace vtr::net::detail {

// What each thread of a core calls.
using core_body = void (*)(void* with, std::size_t core) noexcept;

// Calls `body(with, core)` for each core of `all`, on a thread of its own, the first on the
// caller's, and keeps the doors on another one meanwhile. When a thread cannot be started,
// `body` is called for none, and `all` has that failure (out_of_space, no_space). `Thread` is
// std::thread, or as that.
template <class Thread, class System>
void run_on_threads(doors<System>& all, core_body body, void* with) {
  const auto one = [&all, body, with](std::size_t core) noexcept {
    body(with, core);
    all.finished(core);
  };
  // No program begins before every core has its thread: one might wait for what another prepares.
  enum class gate : std::uint32_t { shut, open, never };
  std::atomic<gate> begins{gate::shut};
  std::vector<Thread> threads;
  Thread keeper;
  try {
    threads.reserve(all.cores() - 1);
    keeper = Thread([&all] { all.keep(); });
    for (std::size_t core = 1; core < all.cores(); ++core)
      threads.emplace_back([&one, &begins, core]() noexcept {
        begins.wait(gate::shut, std::memory_order_acquire);
        if (begins.load(std::memory_order_acquire) == gate::open)
          one(core);
      });
  } catch (const std::bad_alloc&) {
    all.failed(std::current_exception());
  } catch (...) { // std::system_error: a limit on threads, or no memory for its stack
    try {
      raise<out_of_space>(errc::no_space);
    } catch (...) {
      all.failed(std::current_exception());
    }
  }
  const bool all_there = threads.size() + 1 == all.cores();
  begins.store(all_there ? gate::open : gate::never, std::memory_order_release);
  begins.notify_all();
  if (all_there) {
    one(0);
  } else {
    for (std::size_t core = 0; core < all.cores(); ++core)
      all.finished(core); // none begins
  }
  for (Thread& each : threads)
    each.join();
  if (keeper.joinable()) {
    all.quit();
    keeper.join();
  }
}

template <class System, class... Given>
using network_of_core = network_for<on_core<System>, Given...>;

// One core's part, on its own thread: makes its network, and then does as net::run, but that what
// the core has of its own ends between what was spawned and what nobody counts. What the program
// throws is everybody's end, at once: what it spawned may wait for the stop.
template <class System, class Program, class... Kept>
void run_one_core(doors<System>* all, std::size_t index, const Program& program,
                  std::tuple<Kept...>& given) {
  using network = network_of_core<System, Kept...>;
  static_assert(!works_beside<network>);
  network net(all, index);
  exec::executor& loop = net.loop();
  std::exception_ptr failure;
  {
    std::optional<given_here<network, Kept...>> own;
    std::optional<task<void>> work;
    try {
      own.emplace(net, given);
      work.emplace(own->start(net, program));
    } catch (...) {
      failure = std::current_exception();
    }
    if (work) {
      work->handle().resume();
      exec::event_loop(loop, [&] { return work->done(); }, net);
      failure = std::exchange(work->handle().promise().failure, nullptr);
    }
    const auto alone = [&] { return loop.stats().live_tasks == 0; };
    if (!failure) {
      exec::event_loop(loop, alone, net);
    } else {
      if (all != nullptr)
        all->failed(failure);
      net.core().end_all();
      {
        io::cancel_source late;
        const exec::executor::deadline limit(loop, late, loop.now() + leave_within);
        exec::event_loop(loop, [&] { return late.requested() || alone(); }, net);
      }
      if (!alone())
        left_running(failure);
    }
  }
  run(net, [&](network& /*here*/) -> task<void> {
    if (failure)
      std::rethrow_exception(std::exchange(failure, nullptr));
    return []() -> task<void> { co_return; }();
  });
}

// net::run_on_every_core of `System`, on `cores.cores` of its `usable` cores at most. `threads`
// is its run_on_threads. Throws: see the system's.
template <class System, class Program, class... Args>
void run_cores(at_most cores, std::size_t usable,
               void (*threads)(doors<System>& all, core_body body, void* with),
               const Program& program, Args&&... args) {
  check_program<on_core<System>, Program, Args&&...>();
  if (cores.cores == 0)
    raise<invalid_argument>(errc::invalid_argument);
  std::tuple<lent<Args>...> given{std::forward<Args>(args)...};
  const std::size_t count = std::min(cores.cores, usable);
  if (count == 1)
    return run_one_core<System>(nullptr, 0, program, given);
  doors<System> all(count);
  struct call {
    doors<System>& all;
    const Program& program;
    decltype(given)& of;
  } what{all, program, given};
  threads(
      all,
      [](void* with, std::size_t core) noexcept {
        call& it = *static_cast<call*>(with);
        try {
          run_one_core<System>(&it.all, core, it.program, it.of);
        } catch (...) {
          it.all.failed(std::current_exception());
        }
      },
      &what);
  all.rethrow();
}

} // namespace vtr::net::detail
