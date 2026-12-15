// What tracing adds to a throw: a raise caught at once, with the capture linked (every
// raise walks the stack into the ring), and `find` of a caught failure's record.
#include <cstdint>

#include <vtr/bench/bench.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace {

[[gnu::noinline]] void raise_closed() { vtr::raise<vtr::state_conflict>(vtr::errc::closed); }
void (*volatile raise_fn)() = raise_closed;

} // namespace

BENCHMARK("throw-trace: raise and catch, the trace captured", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    try {
      raise_fn();
    } catch (const vtr::state_conflict& e) {
      vtr::bench::do_not_optimize(e);
    }
  }
}

BENCHMARK("throw-trace: find a caught failure's record", n) {
  try {
    raise_fn();
  } catch (const vtr::state_conflict& e) {
    for (std::uint64_t i = 0; i < n; ++i) {
      auto r = vtr::throw_trace::find(e);
      vtr::bench::do_not_optimize(r);
    }
  }
}

VTR_BENCH_MAIN
