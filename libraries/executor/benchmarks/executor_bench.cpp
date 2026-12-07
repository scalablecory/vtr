#include <vtr/bench/bench.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>

namespace {
vtr::task<void> spin(vtr::exec::executor& ex, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i)
    co_await ex.yield();
}
} // namespace

BENCHMARK("executor: yield round trip through the ready queue", n) {
  vtr::sim::world w;
  vtr::sim::virtual_clock c(w);
  vtr::exec::fixed_executor<8> ex{vtr::time::clock_ref(c)};
  vtr::exec::run(ex, spin(ex, n), w);
}

VTR_BENCH_MAIN
