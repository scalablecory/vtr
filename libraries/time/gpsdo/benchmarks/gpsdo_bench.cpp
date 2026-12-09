// What one second of disciplining costs the MCU (estimation, integrity, mode, control).
#include <cstdint>

#include <vtr/bench/bench.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/ensemble.hpp>

using namespace vtr::gpsdo;

BENCHMARK("gpsdo: discipline update (one PPS second)", n) {
  discipline_config c;
  c.ocxo = {0.0, 1e-24, 1e-30, 1e-44};
  c.measurement_variance = 9e-18;
  discipline d(c);
  double phase = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto out = d.update(phase_sample{true, static_cast<std::int64_t>(i), phase});
    d.applied(out.request);
    phase += 1e-12;
    vtr::bench::do_not_optimize(out);
  }
}

BENCHMARK("gpsdo: ensemble update (two measurements)", n) {
  ensemble_config c;
  c.ocxo = {0.0, 1e-24, 1e-30, 1e-44};
  c.tcxo = {0.0, 1e-20, 1e-26, 1e-40};
  c.gnss_variance = 9e-18;
  c.capture_variance = 3e-19;
  ensemble e(c);
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto k = static_cast<std::int64_t>(i);
    auto out = e.update(phase_sample{true, k, 1e-9}, phase_sample{true, k, 2e-9});
    vtr::bench::do_not_optimize(out);
  }
}

VTR_BENCH_MAIN
