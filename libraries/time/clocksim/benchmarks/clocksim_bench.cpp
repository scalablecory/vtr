// Simulation speed: seconds of simulated GPSDO time per wall second bound the twin tests.
#include <cstdint>

#include <vtr/bench/bench.hpp>
#include <vtr/clocksim/clocksim.hpp>

using namespace vtr::clocksim;

BENCHMARK("clocksim: oscillator step (WFM, RWFM, RRFM, flicker)", n) {
  oscillator_params p;
  p.noise = {0.0, 1e-22, 3e-28, 1e-40};
  p.flicker_fm = 1e-12;
  oscillator osc(p, 1);
  for (std::uint64_t i = 0; i < n; ++i)
    osc.step(1.0);
  vtr::bench::do_not_optimize(osc);
}

BENCHMARK("clocksim: receiver PPS", n) {
  gnss_receiver rx(receiver_params{}, 2);
  double s = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    s += rx.pps(static_cast<std::int64_t>(i)).error;
  vtr::bench::do_not_optimize(s);
}

VTR_BENCH_MAIN
