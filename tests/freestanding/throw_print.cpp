// throw_trace::print in a no-OS image (decision 0257): the same calls as in a hosted program,
// to the board's console. Checked by the QEMU test's patterns on what is printed: an exception
// with a cause, to the console and through a callable that then throws; a thrown int; an
// exception never thrown; no memory left and every exception slot taken, when `print` still
// finds every cause. Last, as VTR_THROW_PRINT_FATAL says, an exception ends the image after
// print_uncaught: 1 from a detached task, 2 from a noexcept function.
#include <array>
#include <cstddef>
#include <exception>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/cxxabi/abi.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/throw_trace/print.hpp>

#include "take_all_memory.hpp"

#ifndef VTR_THROW_PRINT_FATAL
#define VTR_THROW_PRINT_FATAL 1
#endif

namespace shop {

struct closed : std::exception {
  const char* what() const noexcept override { return "no flour\nand no eggs"; }
};

[[gnu::noinline]] void read_shelf() { vtr::raise<vtr::io_failure>(vtr::errc::io_failure); }
[[gnu::noinline]] void open_shop() {
  try {
    read_shelf();
  } catch (const vtr::io_failure&) {
    std::throw_with_nested(closed{});
  }
}
[[gnu::noinline]] void count(int cakes) { throw cakes; }

vtr::task<void> bake() {
  open_shop();
  co_return;
}
vtr::task<void> night_shift() { co_await bake(); }

// Caught in the task it is thrown in: with VTR_ASYNC_FRAMES its trace still names the tasks
// that wait for this one (the running frame's chain), and where each waits.
vtr::task<void> weigh() {
  try {
    count(2);
  } catch (...) {
    vtr::throw_trace::print(std::current_exception());
  }
  co_return;
}
vtr::task<void> morning() { co_await weigh(); }

[[gnu::noinline]] void nobody_catches() noexcept { open_shop(); }

} // namespace shop

int vtr::platform::app_main() noexcept {
  namespace trace = vtr::throw_trace;
  trace::print_uncaught();
  try {
    shop::open_shop();
  } catch (const std::exception& e) {
    trace::print(e);
    int lines = 0;
    trace::print(e, [&](std::string_view line) {
      vtr::platform::write("[", 1);
      vtr::platform::write(line.data(), line.size());
      vtr::platform::write("]\n", 2);
      if (++lines == 2)
        throw lines;
    });
    vtr::platform::print("lines taken: %d\n", lines);
  }
  try {
    shop::count(3);
  } catch (...) {
    trace::print(std::current_exception());
  }
  trace::print(shop::closed{});
  trace::print(std::exception_ptr{});
  (void)vtr::start_detached(shop::morning(), nullptr, "morning"); // ends before it returns
  vtr::platform::print("caught where thrown\n");
  if constexpr (VTR_THROW_PRINT_FATAL == 2) { // the detached task's frame needs memory after it
    // Two nests of two, without memory: every slot of the pool.
    const take_all_memory none;
    std::array<std::exception_ptr, 2> held;
    for (std::exception_ptr& one : held)
      try {
        shop::open_shop();
      } catch (...) {
        one = std::current_exception();
      }
    vtr::platform::print("slots taken: %u\n",
                         static_cast<unsigned>(vtr::cxxabi::this_core_state().pool.in_use()));
    trace::print(held[1]);
  }
  vtr::platform::print("throw print ok\n");
  if constexpr (VTR_THROW_PRINT_FATAL == 1)
    (void)vtr::start_detached(shop::night_shift(), nullptr, "night_shift");
  else
    shop::nobody_catches();
  return 1; // not reached
}
