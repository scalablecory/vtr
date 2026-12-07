#include <vtr/bench/bench.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

BENCHMARK("simulation: schedule and run one event", n) {
  sim::world w(1);
  std::uint64_t ran = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    w.after(time::microseconds(1), [&ran] { ++ran; });
    w.wait(time::instant::max());
  }
  bench::do_not_optimize(ran);
}

BENCHMARK("simulation: rng next", n) {
  sim::rng r(1);
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(r.next());
}

VTR_BENCH_MAIN
