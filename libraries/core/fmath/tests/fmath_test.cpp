// fmath against the host libm (glibc's sqrt, exp and log are correctly rounded or
// within 1 ulp) and against closed forms of the distributions.
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vtr/fmath/fmath.hpp>
#include <vtr/testing/testing.hpp>

namespace {
struct rng {
  std::uint64_t s;
  std::uint64_t next() noexcept {
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  double uniform() noexcept { return static_cast<double>(next() >> 11) * 0x1p-53; }
};

// Distance in units in the last place between two finite doubles of the same sign.
std::uint64_t ulps(double a, double b) {
  if (a == b)
    return 0;
  const auto ia = std::bit_cast<std::int64_t>(a), ib = std::bit_cast<std::int64_t>(b);
  return static_cast<std::uint64_t>(ia > ib ? ia - ib : ib - ia);
}

bool close(double got, double want, double tol) {
  const bool ok = std::fabs(got - want) <= tol * std::fmax(1.0, std::fabs(want));
  if (!ok)
    std::printf("  got %.17g want %.17g\n", got, want);
  return ok;
}
} // namespace

TEST_CASE("fmath: sqrt is correctly rounded, subnormals included") {
  rng r{1};
  for (int i = 0; i < 200000; ++i) {
    // Random bit patterns cover every exponent, subnormals and exact squares' neighbours.
    const double x = std::bit_cast<double>(r.next() & 0x7fffffffffffffffull);
    if (!std::isfinite(x))
      continue;
    REQUIRE(vtr::fmath::sqrt(x) == std::sqrt(x));
  }
  for (std::uint64_t k = 1; k < 5000; ++k) { // exact squares and their neighbours
    const double s = static_cast<double>(k * k);
    REQUIRE(vtr::fmath::sqrt(s) == static_cast<double>(k));
    REQUIRE(vtr::fmath::sqrt(std::nextafter(s, 0.0)) == std::sqrt(std::nextafter(s, 0.0)));
    REQUIRE(vtr::fmath::sqrt(std::nextafter(s, 1e300)) == std::sqrt(std::nextafter(s, 1e300)));
  }
  CHECK(std::isnan(vtr::fmath::sqrt(-1.0)));
  CHECK(std::signbit(vtr::fmath::sqrt(-0.0)));
  CHECK(vtr::fmath::sqrt(vtr::fmath::inf) == vtr::fmath::inf);
  CHECK(vtr::fmath::sqrt(0x1p-1074) == 0x1p-537);
  static_assert(vtr::fmath::sqrt(2.25) == 1.5);
}

TEST_CASE("fmath: exp and expm1 are within 1 ulp of libm") {
  rng r{2};
  std::uint64_t worst = 0;
  for (int i = 0; i < 200000; ++i) {
    const double x = (r.uniform() * 2 - 1) * 745.0;
    const double want = std::exp(x);
    if (want == 0 || std::isinf(want) || want < 0x1p-1022)
      continue;
    const auto u = ulps(vtr::fmath::exp(x), want);
    worst = u > worst ? u : worst;
  }
  CHECK(worst <= 1);
  for (int i = 0; i < 100000; ++i) {
    const double x = (r.uniform() * 2 - 1) * 0.5;
    REQUIRE(ulps(vtr::fmath::expm1(x), std::expm1(x)) <= 2);
  }
  CHECK(vtr::fmath::exp(0.0) == 1.0);
  CHECK(vtr::fmath::exp(710.0) == vtr::fmath::inf);
  CHECK(vtr::fmath::exp(-746.0) == 0.0);
  CHECK(vtr::fmath::exp(-740.0) > 0.0); // subnormal results
  CHECK(close(vtr::fmath::exp(-740.0), std::exp(-740.0), 1e-300));
  CHECK(vtr::fmath::expm1(1e-300) == 1e-300);
}

TEST_CASE("fmath: log and log1p are within 1 ulp of libm") {
  rng r{3};
  std::uint64_t worst = 0;
  for (int i = 0; i < 200000; ++i) {
    const double x = std::bit_cast<double>(r.next() & 0x7fefffffffffffffull);
    if (x == 0)
      continue;
    const auto u = ulps(vtr::fmath::log(x), std::log(x));
    worst = u > worst ? u : worst;
  }
  CHECK(worst <= 1);
  for (int i = 0; i < 100000; ++i) { // near 1, where cancellation would show
    const double x = 1.0 + (r.uniform() * 2 - 1) * 1e-3;
    REQUIRE(ulps(vtr::fmath::log(x), std::log(x)) <= 1);
    const double y = (r.uniform() * 2 - 1) * 0.4;
    REQUIRE(ulps(vtr::fmath::log1p(y), std::log1p(y)) <= 2);
  }
  CHECK(vtr::fmath::log(1.0) == 0.0);
  CHECK(vtr::fmath::log(0.0) == -vtr::fmath::inf);
  CHECK(std::isnan(vtr::fmath::log(-1.0)));
  CHECK(close(vtr::fmath::log1p(3.0), std::log1p(3.0), 1e-16));
}

TEST_CASE("fmath: lgamma matches libm within 1e-14") {
  rng r{4};
  for (int i = 0; i < 50000; ++i) {
    // Log-uniform over [1e-6, 1e6].
    const double x = std::exp((r.uniform() * 2 - 1) * 13.8);
    REQUIRE(close(vtr::fmath::lgamma(x), std::lgamma(x), 1e-14));
  }
  CHECK(close(vtr::fmath::lgamma(1.0), 0.0, 1e-15));
  CHECK(close(vtr::fmath::lgamma(0.5), 0.5723649429247001, 1e-15)); // log sqrt(pi)
  CHECK(std::isnan(vtr::fmath::lgamma(0.0)));
}

TEST_CASE("fmath: incomplete gamma matches closed forms in both tails") {
  rng r{5};
  for (int i = 0; i < 20000; ++i) {
    const double x = std::exp((r.uniform() * 2 - 1) * 6);
    // a = 1: P = 1 - e^-x; a = 1/2: P = erf(sqrt x).
    REQUIRE(close(vtr::fmath::gamma_p(1.0, x), -std::expm1(-x), 2e-15));
    REQUIRE(close(vtr::fmath::gamma_q(1.0, x), std::exp(-x), 2e-14));
    REQUIRE(close(vtr::fmath::gamma_p(0.5, x), std::erf(std::sqrt(x)), 2e-15));
    // The small tail keeps its relative accuracy.
    const double q = vtr::fmath::gamma_q(0.5, x);
    REQUIRE(std::fabs(q - std::erfc(std::sqrt(x))) <= 1e-13 * std::erfc(std::sqrt(x)));
  }
  // a = 3: Q = e^-x (1 + x + x^2/2).
  for (const double x : {0.1, 1.0, 5.0, 40.0, 200.0})
    CHECK(close(vtr::fmath::gamma_q(3.0, x), std::exp(-x) * (1 + x + x * x / 2),
                1e-13 * std::exp(-x) * (1 + x + x * x / 2) + 1e-300));
}

TEST_CASE("fmath: normal quantile inverts the CDF to full precision") {
  CHECK(close(vtr::fmath::normal_quantile(0.975), 1.959963984540054, 1e-15));
  CHECK(close(vtr::fmath::normal_quantile(0.5), 0.0, 1e-300));
  rng r{6};
  for (int i = 0; i < 20000; ++i) {
    const double p = std::exp(-r.uniform() * 600); // down to 1e-260
    const double z = vtr::fmath::normal_quantile(p);
    const double back = 0.5 * std::erfc(-z / std::sqrt(2.0));
    // The inverse's condition number grows as z^2 (one ulp of z moves Phi(z) by about
    // z^2 * 1.1e-16 relative); the refinement's own CDF is good to about 1e-15.
    if (std::fabs(back - p) > (1 + z * z) * 2e-15 * p)
      std::fprintf(stderr, "  p %.17g z %.17g back %.17g\n", p, z, back);
    REQUIRE(std::fabs(back - p) <= (1 + z * z) * 2e-15 * p);
    // The upper quantile of 1 - p mirrors the lower one of the tail 1 - p represents
    // (1 - p itself rounds when p is small).
    const double upper = 1 - p;
    if (upper < 1.0)
      REQUIRE(close(vtr::fmath::normal_quantile(upper), -vtr::fmath::normal_quantile(1 - upper),
                    1e-14));
  }
}

TEST_CASE("fmath: chi-squared quantiles invert the CDF and match closed forms") {
  rng r{7};
  for (int i = 0; i < 20000; ++i) {
    const double p = r.uniform() * 0.999998 + 1e-6;
    // nu = 2: x = -2 log(1 - p); nu = 1: x = Phi^-1((1 + p) / 2)^2.
    REQUIRE(close(vtr::fmath::chi2_quantile(p, 2), -2 * std::log1p(-p), 1e-12));
    const double z = vtr::fmath::normal_quantile((1 + p) / 2);
    REQUIRE(close(vtr::fmath::chi2_quantile(p, 1), z * z, 1e-11));
    // Any nu, from 0.1 to 1e5 (fractional degrees of freedom occur in EDF).
    const double nu = std::exp((r.uniform() * 2 - 1) * 6.9 + 2.3);
    const double x = vtr::fmath::chi2_quantile(p, nu);
    if (x < 1e-300)
      continue; // a subnormal quantile (nu ~ 0.01) cannot carry full precision
    const double tail = p < 0.5 ? vtr::fmath::chi2_cdf(x, nu) : vtr::fmath::chi2_sf(x, nu);
    const double want = p < 0.5 ? p : 1 - p;
    // One ulp of x moves the tail by x pdf(x) * 2.2e-16; allow a few.
    const double slack = 8 * 2.2e-16 * vtr::fmath::detail::gamma_prefix(nu / 2, x / 2);
    if (!(std::fabs(tail - want) <= 1e-13 * want + slack))
      std::fprintf(stderr, "  p %.17g nu %.17g x %.17g tail %.17g\n", p, nu, x, tail);
    REQUIRE(std::fabs(tail - want) <= 1e-13 * want + slack);
  }
  CHECK(close(vtr::fmath::chi2_quantile(0.95, 10), 18.307038053275146, 1e-13));
  CHECK(close(vtr::fmath::chi2_quantile(0.05, 10), 3.9402991361190600, 1e-13));
  CHECK(vtr::fmath::chi2_quantile(0.0, 3) == 0.0);
  CHECK(std::isnan(vtr::fmath::chi2_quantile(0.5, 0)));
}
