// print_uncaught (print.hpp): an archive member of its own, so that only a program that calls it
// has the strong definitions here, which take the place of weak ones: coro's
// `escaped_detached`, and in an image the platform's `std::terminate`. On Windows, where a weak
// function in a header does not link, coro has a pointer to set, and the terminate handler of
// each new thread is hal/windows/throw-trace-windows's.
#define VTR_CORO_ESCAPED_DETACHED_ELSEWHERE
#include <atomic>
#include <cstdlib>
#include <exception>
#include <string_view>
#include <vtr/coro/detached.hpp>
#include <vtr/throw_trace/print.hpp>
#include <vtr/throw_trace/printer.hpp>

#if !__STDC_HOSTED__
// What an image's platform wants done before the first word of a program that ends: a motor's pin
// let go, since the text takes milliseconds. Null where the platform has none.
extern "C" [[gnu::weak]] void vtr_program_ends() noexcept;
#endif

namespace vtr::throw_trace {
namespace {

constexpr std::string_view heading = "terminate, with this exception:\n";

#if !__STDC_HOSTED__
void tell_platform() noexcept {
  if (vtr_program_ends != nullptr)
    vtr_program_ends();
}
#endif

void print_last(const std::exception_ptr& thrown) noexcept {
  detail::write_line(heading);
  print(thrown);
}

// What ends the program prints the current exception. A failure in that ends the program
// without printing again.
void print_current() noexcept {
#if __STDC_HOSTED__
  static constinit thread_local bool printing = false;
#else
  static constinit bool printing = false;
#endif
  if (printing)
    return;
  printing = true;
  if (const std::exception_ptr thrown = std::current_exception()) {
    print_last(thrown);
    return;
  }
#ifdef _WIN32
  // One that leaves a noexcept function below a handler that would have caught it.
  if (const detail::view thrown = detail::on_its_way(); thrown.object != nullptr) {
    detail::write_line(heading);
    detail::print_to(thrown);
  }
#elif VTR_ASYNC_FRAMES && __STDC_HOSTED__
  // No exception: the coroutines that called it (decision 0107 item 4). An image's panic,
  // which std::terminate ends in, prints them.
  detail::print_current_tasks("terminate, in these tasks (the running one first):");
#endif
}

#if __STDC_HOSTED__
constinit std::atomic<std::terminate_handler> earlier{nullptr};

[[noreturn]] void print_and_end() noexcept {
  print_current();
  if (const std::terminate_handler next = earlier.load(std::memory_order_acquire))
    next();
  std::abort();
}

void set_handler() noexcept {
  const std::terminate_handler before = std::set_terminate(print_and_end);
  if (before != print_and_end)
    earlier.store(before, std::memory_order_release);
}
#endif

} // namespace

void print_uncaught() noexcept {
#if __STDC_HOSTED__
  set_handler();
#endif
#ifdef _WIN32
  vtr::detail::before_escape_panic = print_last;
  detail::on_each_new_thread(set_handler);
#endif
}

} // namespace vtr::throw_trace

#ifndef _WIN32
// Not in an opened namespace: that would make coro's one this component's as well, to the
// footprint checks (tools/registry.py).
void vtr::detail::escaped_detached(const char* name, const std::exception_ptr& failure) noexcept {
#if !__STDC_HOSTED__
  vtr::throw_trace::tell_platform();
#endif
  vtr::throw_trace::print_last(failure);
  panic_escaped(name, failure);
}
#endif

#if !__STDC_HOSTED__
namespace std {
void terminate() noexcept {
  vtr::throw_trace::tell_platform();
  vtr::throw_trace::print_current();
  vtr_panic_handler("std::terminate", "", 0);
}
} // namespace std
#endif
