#include <cmath>
#include <cstdint>
#include <vtr/linalg/linalg.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::linalg;

namespace {
struct rng {
  std::uint64_t s;
  std::uint64_t next() noexcept {
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  double uniform() noexcept { return static_cast<double>(next() >> 11) * 0x1p-53 * 2 - 1; }
};

template <std::size_t R, std::size_t C>
matrix<R, C> random_matrix(rng& r) {
  matrix<R, C> m;
  for (auto& v : m.a)
    v = r.uniform();
  return m;
}
// B B^T + eps I: symmetric positive definite, with a spread of scales like a covariance.
template <std::size_t N>
matrix<N, N> random_spd(rng& r, double spread) {
  auto b = random_matrix<N, N>(r);
  for (std::size_t i = 0; i < N; ++i)
    for (std::size_t j = 0; j < N; ++j)
      b(i, j) *= std::pow(spread, static_cast<double>(i) / N);
  return b * transpose(b) + 1e-3 * std::pow(spread, 0.0) * matrix<N, N>::identity();
}
template <std::size_t R, std::size_t C>
double max_abs(const matrix<R, C>& m) {
  double s = 0;
  for (const double v : m.a)
    s = std::fabs(v) > s ? std::fabs(v) : s;
  return s;
}
} // namespace

TEST_CASE("linalg: products, transpose and outer products") {
  matrix<2, 3> a{{1, 2, 3, 4, 5, 6}};
  matrix<3, 2> b{{7, 8, 9, 10, 11, 12}};
  const auto c = a * b;
  CHECK(c == (matrix<2, 2>{{58, 64, 139, 154}}));
  CHECK(transpose(a) == (matrix<3, 2>{{1, 4, 2, 5, 3, 6}}));
  vector<2> x{{1, 2}};
  vector<3> y{{3, 4, 5}};
  CHECK(outer(x, y) == (matrix<2, 3>{{3, 4, 5, 6, 8, 10}}));
  CHECK(dot(y, y) == 50.0);
  static_assert(matrix<3, 3>::identity()(1, 1) == 1.0);
}

TEST_CASE("linalg: LDL^T and Cholesky reconstruct and solve SPD systems") {
  rng r{1};
  for (int t = 0; t < 2000; ++t) {
    const auto a = random_spd<5>(r, 1e6);
    ldlt<5> f;
    REQUIRE(f.factor(a));
    // L D L^T == A
    matrix<5, 5> d;
    for (std::size_t i = 0; i < 5; ++i)
      d(i, i) = f.d()[i];
    REQUIRE(max_abs(f.l() * d * transpose(f.l()) - a) <= 1e-12 * max_abs(a));
    const auto b = random_matrix<5, 2>(r);
    const auto x = f.solve(b);
    REQUIRE(max_abs(a * x - b) <= 1e-9 * (max_abs(a) * max_abs(x) + max_abs(b)));
    cholesky<5> c;
    REQUIRE(c.factor(a));
    REQUIRE(max_abs(c.l() * transpose(c.l()) - a) <= 1e-12 * max_abs(a));
    REQUIRE(max_abs(c.solve(b) - x) <= 1e-8 * (max_abs(x) + 1));
  }
}

TEST_CASE("linalg: indefinite or singular matrices are refused, not turned into NaN") {
  const matrix<2, 2> indefinite{{1, 2, 2, 1}};
  ldlt<2> f;
  CHECK(!f.factor(indefinite));
  CHECK(!f.ok());
  cholesky<2> c;
  CHECK(!c.factor(indefinite));
  const matrix<2, 2> singular{{1, 1, 1, 1}};
  CHECK(!f.factor(singular));
  ud<2> u;
  CHECK(!u.factor(indefinite));
  const matrix<2, 2> nan_matrix{{vtr::fmath::nan, 0, 0, 1}};
  CHECK(!f.factor(nan_matrix));
}

TEST_CASE("linalg: UD factors reconstruct covariances spanning 30 decades") {
  rng r{2};
  for (int t = 0; t < 2000; ++t) {
    // Clock covariances: phase ~1e-18 s^2, frequency ~1e-24, drift ~1e-36.
    auto p = random_spd<3>(r, 1.0);
    const double s[3] = {1e-9, 1e-12, 1e-18};
    for (std::size_t i = 0; i < 3; ++i)
      for (std::size_t j = 0; j < 3; ++j)
        p(i, j) *= s[i] * s[j];
    ud<3> f;
    REQUIRE(f.factor(p));
    const auto back = f.compose();
    for (std::size_t i = 0; i < 3; ++i)
      for (std::size_t j = 0; j < 3; ++j)
        REQUIRE(std::fabs(back(i, j) - p(i, j)) <= 1e-12 * std::sqrt(p(i, i) * p(j, j)));
    for (std::size_t i = 0; i < 3; ++i) {
      REQUIRE(f.u(i, i) == 1.0);
      REQUIRE(f.d[i] > 0.0);
    }
  }
}

TEST_CASE("linalg: QR least squares matches the normal equations when well conditioned") {
  rng r{3};
  for (int t = 0; t < 2000; ++t) {
    const auto a = random_matrix<12, 4>(r);
    const auto b = random_matrix<12, 1>(r);
    const auto q = lstsq(a, b);
    REQUIRE(q.full_rank);
    ldlt<4> ne;
    REQUIRE(ne.factor(transpose(a) * a));
    const auto x = ne.solve(transpose(a) * b);
    REQUIRE(max_abs(q.x - x) <= 1e-10 * (max_abs(x) + 1));
    const auto res = b - a * q.x;
    REQUIRE(std::fabs(q.residual_norm2 - dot(res, res)) <= 1e-12 * (dot(b, b) + 1));
  }
}

TEST_CASE("linalg: QR keeps accuracy where the normal equations lose it") {
  // A polynomial fit in raw seconds (a Vandermonde matrix, condition ~1e8): QR recovers
  // the exact coefficients of noise-free data to about 1e-8 relative; the normal
  // equations (condition ~1e16) cannot.
  matrix<40, 4> a;
  vector<40> b;
  const double coef[4] = {3.0, -2.0, 0.5, 1e-3};
  for (std::size_t i = 0; i < 40; ++i) {
    const double t = 100.0 + static_cast<double>(i);
    double p = 1.0, y = 0.0;
    for (std::size_t j = 0; j < 4; ++j) {
      a(i, j) = p;
      y += coef[j] * p;
      p *= t;
    }
    b[i] = y;
  }
  const auto q = lstsq(a, b);
  REQUIRE(q.full_rank);
  CHECK(std::fabs(q.x[3] - 1e-3) <= 1e-9);
  CHECK(std::fabs(q.x[0] - 3.0) <= 1e-3);
}

TEST_CASE("linalg: rank-deficient least squares is reported") {
  matrix<5, 3> a;
  vector<5> b;
  for (std::size_t i = 0; i < 5; ++i) {
    a(i, 0) = static_cast<double>(i);
    a(i, 1) = 2.0 * static_cast<double>(i); // a multiple of column 0
    a(i, 2) = 1.0;
    b[i] = static_cast<double>(i);
  }
  CHECK(!lstsq(a, b).full_rank);
  matrix<3, 2> zero;
  CHECK(!lstsq(zero, vector<3>{}).full_rank);
}

TEST_CASE("linalg: NNLS equals the best feasible subset solution") {
  rng r{4};
  for (int t = 0; t < 3000; ++t) {
    const auto a = random_matrix<8, 3>(r);
    const auto b = random_matrix<8, 1>(r);
    const auto n = nnls(a, b);
    REQUIRE(n.converged);
    for (std::size_t j = 0; j < 3; ++j)
      REQUIRE(n.x[j] >= 0.0);
    // Brute force: every subset of active columns, unconstrained, keep the feasible best.
    double best = dot(b, b);
    for (unsigned mask = 1; mask < 8; ++mask) {
      matrix<8, 3> sub;
      std::size_t k = 0;
      matrix<8, 3> cols;
      for (std::size_t j = 0; j < 3; ++j)
        if (mask & (1u << j)) {
          for (std::size_t i = 0; i < 8; ++i)
            cols(i, k) = a(i, j);
          ++k;
        }
      // Solve with k columns by padding the rest with pinned zeros.
      matrix<11, 3> ap;
      vector<11> bp;
      for (std::size_t i = 0; i < 8; ++i) {
        for (std::size_t j = 0; j < 3; ++j)
          ap(i, j) = j < k ? cols(i, j) : 0.0;
        bp[i] = b[i];
      }
      for (std::size_t j = k; j < 3; ++j)
        ap(8 + j, j) = 1.0;
      const auto s = lstsq(ap, bp);
      bool feasible = s.full_rank;
      for (std::size_t j = 0; j < k; ++j)
        feasible = feasible && s.x[j] >= 0.0;
      if (feasible && s.residual_norm2 < best)
        best = s.residual_norm2;
      static_cast<void>(sub);
    }
    REQUIRE(std::fabs(n.residual_norm2 - best) <= 1e-10 * (best + 1e-12));
  }
}
