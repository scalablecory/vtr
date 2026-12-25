// Cost of the freestanding math against what the estimators call per update.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/fmath/single.hpp>

BENCHMARK("fmath: sqrt", n) {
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

BENCHMARK("fmath: tan", n) {
  double x = -6.0, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::tan(x);
    x = x < 6.0 ? x + 1e-6 : -6.0;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: asin", n) {
  double x = -1.0, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::asin(x);
    x = x < 0.999 ? x + 1e-6 : -1.0;
  }
  vtr::bench::do_not_optimize(s);
}

// The functions for float: an angle from a sensor, a sine wave, a level, an exponential decay.
BENCHMARK("fmath: atan2f", n) {
  float y = -50.0f, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(y);
    s += vtr::fmath::atan2f(y, 20.0f);
    y = y < 50.0f ? y + 1e-3f : -50.0f;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: sinf, |x| < 2pi", n) {
  float x = -6.0f, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::sinf(x);
    x = x < 6.0f ? x + 1e-3f : -6.0f;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: powf(x, 2.4), x in (0, 1)", n) {
  float x = 0.001f, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::powf(x, 2.4f);
    x = x < 0.999f ? x + 1e-4f : 0.001f;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("fmath: expf", n) {
  float x = -3.0f, s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += vtr::fmath::expf(x);
    x = x < 3.0f ? x + 1e-3f : -3.0f;
  }
  vtr::bench::do_not_optimize(s);
}

VTR_BENCH_MAIN
