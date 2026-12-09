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

// The functions color calls per pixel: transfer curves (pow), Lab (cbrt), LCh (atan2,
// hypot, sin, cos).
BENCHMARK("fmath: pow(x, 2.4), x in (0, 1)", n) {
  double x = 0.001, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::pow(x, 2.4);
    x = x < 0.999 ? x + 1e-6 : 0.001;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: cbrt", n) {
  double x = 0.001, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::cbrt(x);
    x += 1e-6;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: hypot", n) {
  double x = 0.5, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::hypot(x, 30.0);
    x += 1e-6;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: sin, |x| < 2pi", n) {
  double x = -6.0, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::sin(x);
    x = x < 6.0 ? x + 1e-6 : -6.0;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: sin, x near 1e300 (Payne-Hanek)", n) {
  double x = 1e300, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::sin(x);
    x += 1e284;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: atan2", n) {
  double y = -50.0, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(y);
    s += vtr::fmath::atan2(y, 20.0);
    y = y < 50.0 ? y + 1e-5 : -50.0;
  }
  vtr::bench::do_not_optimize(s);
}

VTR_BENCH_MAIN
