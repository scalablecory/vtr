// The sizes a clock estimator uses: 3x3 (phase, frequency, drift) and 6x6 (two clocks).
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/linalg/fit.hpp>
#include <vtr/linalg/linalg.hpp>

using namespace vtr::linalg;

namespace {
template <std::size_t N>
matrix<N, N> spd() {
  matrix<N, N> m;
  for (std::size_t i = 0; i < N; ++i)
    for (std::size_t j = 0; j < N; ++j)
      m(i, j) = 1.0 / static_cast<double>(i + j + 1) + (i == j ? 1.0 : 0.0);
  return m;
}
} // namespace

BENCHMARK("linalg: 3x3 product", n) {
  auto a = spd<3>();
  const auto b = spd<3>();
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(a);
    a = 0.5 * (a * b);
  }
  vtr::bench::do_not_optimize(a);
}

BENCHMARK("linalg: 6x6 LDL^T factor and solve", n) {
  const auto a = spd<6>();
  vector<6> b;
  b[0] = 1.0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(b);
    ldlt<6> f;
    f.factor(a);
    b = f.solve(b);
  }
  vtr::bench::do_not_optimize(b);
}

BENCHMARK("linalg: 3x3 UD factor", n) {
  const auto a = spd<3>();
  ud<3> f;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(a);
    f.factor(a);
    vtr::bench::do_not_optimize(f);
  }
}

BENCHMARK("linalg: 40x4 QR least squares", n) {
  matrix<40, 4> a;
  vector<40> b;
  for (std::size_t i = 0; i < 40; ++i) {
    for (std::size_t j = 0; j < 4; ++j)
      a(i, j) = 1.0 / static_cast<double>(i + j + 1);
    b[i] = static_cast<double>(i);
  }
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(b);
    auto r = lstsq(a, b);
    vtr::bench::do_not_optimize(r);
  }
}

BENCHMARK("linalg: 6x5 non-negative least squares", n) {
  matrix<6, 5> a;
  vector<6> b;
  for (std::size_t i = 0; i < 6; ++i) {
    for (std::size_t j = 0; j < 5; ++j)
      a(i, j) = 1.0 / static_cast<double>(i + j + 1);
    b[i] = static_cast<double>(i);
  }
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(b);
    auto r = nnls(a, b);
    vtr::bench::do_not_optimize(r);
  }
}

// One measurement each. The answer is asked for at the end only.
BENCHMARK("linalg: a point into a line_fitter", n) {
  line_fitter points;
  double at = 0.0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(at);
    points.add(at, 3.0 * at + 1.0);
    at += 1.0;
  }
  auto r = points.fit();
  vtr::bench::do_not_optimize(r);
}

BENCHMARK("linalg: a point into a linear_fitter<3>", n) {
  linear_fitter<3> points;
  double at = 0.0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(at);
    points.add({at, at * at, 1.0 / (at + 1.0)}, 3.0 * at + 1.0);
    at += 1.0;
  }
  auto r = points.fit();
  vtr::bench::do_not_optimize(r);
}

BENCHMARK("linalg: a line from a fitter's points", n) {
  line_fitter points;
  for (int i = 0; i < 40; ++i)
    points.add(i, 3.0 * i + 1.0 / (i + 1.0));
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(points);
    auto r = points.fit();
    vtr::bench::do_not_optimize(r);
  }
}

VTR_BENCH_MAIN
