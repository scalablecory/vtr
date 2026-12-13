// Per-update costs of the control path.
#include <cstdint>

#include <vtr/bench/bench.hpp>
#include <vtr/servo/actuator.hpp>
#include <vtr/servo/pi.hpp>
#include <vtr/servo/two_dac.hpp>

using namespace vtr::servo;

BENCHMARK("servo: PI update", n) {
  pi_controller pi(pi_gains::from_time_constant(100.0), -1e-6, 1e-6, 1e-8);
  double e = 1e-9;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(e);
    e = -0.5 * pi.update(e, 1.0);
  }
}

BENCHMARK("servo: second-order sigma-delta code", n) {
  sigma_delta<2> sd(0, (1 << 20) - 1, 16);
  std::int64_t req = (std::int64_t{1} << 35) + 12345;
  std::int64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(req);
    sum += sd.next(req);
  }
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("servo: EFC model learn + inverse", n) {
  efc_model m(0, (1 << 20) - 1, 5e-8);
  double code = 1000.0;
  for (std::uint64_t i = 0; i < n; ++i) {
    m.learn(code, 1e-9);
    code = m.inverse(2e-9);
    vtr::bench::do_not_optimize(code);
  }
}

BENCHMARK("servo: two-DAC update + observe", n) {
  two_dac_config c;
  c.coarse_max = 65535;
  c.coarse_start = 32768;
  c.fine_max = 65535;
  c.fine_gain = 40e-3 / 65536 * 1e-6;
  c.ratio = 100.0;
  c.ratio_sigma = 1.0;
  c.tau_coarse = 100.0;
  c.excursion_bound = 1e-11;
  c.window = 100.0;
  c.max_coarse_step = 64;
  two_dac_actuator<1> a(c);
  // Near the fine range's edge, so the loop runs through recentring windows and fits.
  double y = 0.8 * 32767.5 * c.fine_gain;
  std::int64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(y);
    const auto codes = a.update(y, 1.0);
    a.observe(1e-9);
    sum += codes.fine + codes.coarse;
    if (!a.recentring() && (i & 1023) == 0)
      y = -y; // back to the other edge
  }
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
