// What the capture costs on Windows. Built twice, with it (throw_trace_windows_bench) and
// without (throw_untraced_windows_bench): the difference is the capture's.
#include <cstdint>
#include <exception>

#include <vtr/bench/bench.hpp>
#include <vtr/core/failure.hpp>

namespace {

[[gnu::noinline]] void raise_closed() { vtr::raise<vtr::state_conflict>(vtr::errc::closed); }
void (*volatile raise_fn)() = raise_closed;

} // namespace

BENCHMARK("throw-trace-windows: raise and catch", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    try {
      raise_fn();
    } catch (const vtr::state_conflict& e) {
      vtr::bench::do_not_optimize(e);
    }
  }
}

BENCHMARK("throw-trace-windows: raise, hold, rethrow and catch", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    std::exception_ptr held;
    try {
      raise_fn();
    } catch (...) {
      held = std::current_exception();
    }
    try {
      std::rethrow_exception(held);
    } catch (const vtr::state_conflict& e) {
      vtr::bench::do_not_optimize(e);
    }
  }
}

// What a coroutine that ends without an exception does with its empty one.
BENCHMARK("throw-trace-windows: an empty exception_ptr made and destroyed", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    std::exception_ptr none;
    vtr::bench::do_not_optimize(none);
  }
}

VTR_BENCH_MAIN
