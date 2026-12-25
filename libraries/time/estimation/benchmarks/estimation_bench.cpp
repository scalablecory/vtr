// What the disciplining loop pays per measurement.
#include <cstdint>
#include <vector>

#include <vtr/bench/bench.hpp>
#include <vtr/estimation/clock_filter.hpp>
#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/estimation/regression.hpp>

using namespace vtr::estimation;
using namespace vtr::linalg;

BENCHMARK("estimation: 3-state UD Kalman predict + scalar update", n) {
  const clock_noise noise{1e-18, 1e-22, 3e-28, 1e-40};
  const auto f = clock_transition(1.0);
  const auto q = clock_process_noise(noise, 1.0);
  ud_kalman<3> ud;
  ud.init(vector<3>{}, matrix<3, 3>::diagonal({1e-10, 1e-14, 1e-24}));
  double z = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    ud.predict(f, q);
    vtr::bench::do_not_optimize(z);
    ud.update(vector<3>{{1, 0, 0}}, z, noise.r);
    z += 1e-12;
  }
  vtr::bench::do_not_optimize(ud);
}

BENCHMARK("estimation: 6-state UD Kalman predict + two scalar updates", n) {
  ud_kalman<6> ud;
  ud.init(vector<6>{}, matrix<6, 6>::identity());
  auto f = matrix<6, 6>::identity();
  f(0, 1) = f(3, 4) = 1.0;
  const auto q = 1e-6 * matrix<6, 6>::identity();
  for (std::uint64_t i = 0; i < n; ++i) {
    ud.predict(f, q);
    ud.update(vector<6>{{1, 0, 0, 0, 0, 0}}, 0.1, 1.0);
    ud.update(vector<6>{{0, 0, 0, 1, 0, 0}}, 0.2, 1.0);
  }
  vtr::bench::do_not_optimize(ud);
}

BENCHMARK("estimation: exact sliding line fit (window 64), add + slope", n) {
  static std::vector<exact_line::sample> buf(64);
  exact_line fit(buf);
  for (std::uint64_t i = 0; i < n; ++i) {
    fit.add(static_cast<std::int64_t>(i) * 1000, static_cast<std::int64_t>(i * 7 % 1000));
    auto s = fit.slope();
    vtr::bench::do_not_optimize(s);
  }
}

BENCHMARK("estimation: RLS with 3 parameters", n) {
  rls<3> est(vector<3>{}, 1e6, 0.999);
  double z = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(z);
    est.update(vector<3>{{1.0, static_cast<double>(i % 7), 0.5}}, z);
    z += 0.001;
  }
  vtr::bench::do_not_optimize(est);
}

BENCHMARK("estimation: clock_filter, one minute and one reading", n) {
  namespace timebase = vtr::timebase;
  clock_filter clock({.kind = plain_crystal,
                      .offset_within = timebase::s(1),
                      .rate_within = timebase::per_million(100)});
  for (std::uint64_t i = 0; i < n; ++i) {
    clock.pass(timebase::s(60));
    const double ms = static_cast<double>(i * 7 % 11) - 5; // readings that jitter by 3 ms
    vtr::bench::do_not_optimize(clock.add(timebase::ahead(timebase::ms(ms)), //
                                          {.jitter = timebase::ms(3)}));
  }
  vtr::bench::do_not_optimize(clock);
}

VTR_BENCH_MAIN
