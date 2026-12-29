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
#include <tuple>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/net/detail/doors.hpp>
#include <vtr/net/every_core.hpp>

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
