// Cost of the freestanding math against what the estimators call per update.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/fmath/fmath.hpp>

BENCHMARK("fmath: sqrt (correctly rounded, integer root)", n) {
  double x = 2.0, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::sqrt(x);
    x += 1.0;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: exp", n) {
  double x = -3.0, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::exp(x);
    x += 1e-6;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: log", n) {
  double x = 0.5, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::log(x);
    x += 1e-6;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: chi2_quantile(0.975, nu)", n) {
  double nu = 3.0, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(nu);
    s += vtr::fmath::chi2_quantile(0.975, nu);
    nu += 0.01;
  }
  vtr::bench::do_not_optimize(s);
}

VTR_BENCH_MAIN
