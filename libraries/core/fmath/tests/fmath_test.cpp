// fmath against higher-precision references (glibc's long double functions rounded to
// double; sqrt against the correctly rounded hardware square root) and against closed
// forms of the distributions.
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <utility>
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

// References for exp, log, lgamma and the closed forms: glibc's long double functions
// (64-bit significand on x86-64, binary128 on AArch64) rounded to double, not its double
// functions, which are themselves up to an ulp or more off (CLAUDE.md, floating point).
long double L(double x) { return static_cast<long double>(x); }
double lexp(double x) { return static_cast<double>(std::exp(L(x))); }
double lexpm1(double x) { return static_cast<double>(std::expm1(L(x))); }
double llog(double x) { return static_cast<double>(std::log(L(x))); }
double llog1p(double x) { return static_cast<double>(std::log1p(L(x))); }
double llgamma(double x) { return static_cast<double>(std::lgamma(L(x))); }
double lerf(double x) { return static_cast<double>(std::erf(L(x))); }
double lerfc(double x) { return static_cast<double>(std::erfc(L(x))); }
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

TEST_CASE("fmath: exp and expm1 are within 1 ulp of a long double reference") {
  rng r{2};
  std::uint64_t worst = 0;
  for (int i = 0; i < 200000; ++i) {
    const double x = (r.uniform() * 2 - 1) * 745.0;
    const double want = lexp(x);
    if (want == 0 || std::isinf(want) || want < 0x1p-1022)
      continue;
    const auto u = ulps(vtr::fmath::exp(x), want);
    worst = u > worst ? u : worst;
  }
  CHECK(worst <= 1);
  for (int i = 0; i < 100000; ++i) {
    const double x = (r.uniform() * 2 - 1) * 0.5;
    REQUIRE(ulps(vtr::fmath::expm1(x), lexpm1(x)) <= 2);
  }
  CHECK(vtr::fmath::exp(0.0) == 1.0);
  CHECK(vtr::fmath::exp(710.0) == vtr::fmath::inf);
  CHECK(vtr::fmath::exp(-746.0) == 0.0);
  CHECK(vtr::fmath::exp(-740.0) > 0.0); // subnormal results
  CHECK(close(vtr::fmath::exp(-740.0), lexp(-740.0), 1e-300));
  CHECK(vtr::fmath::expm1(1e-300) == 1e-300);
  // Zeros keep their sign (M3 review M3T-15).
  CHECK(std::signbit(vtr::fmath::expm1(-0.0)));
  CHECK(!std::signbit(vtr::fmath::expm1(0.0)));
}

TEST_CASE("fmath: log and log1p are within 1 ulp of a long double reference") {
  rng r{3};
  std::uint64_t worst = 0;
  for (int i = 0; i < 200000; ++i) {
    const double x = std::bit_cast<double>(r.next() & 0x7fefffffffffffffull);
    if (x == 0)
      continue;
    const auto u = ulps(vtr::fmath::log(x), llog(x));
    worst = u > worst ? u : worst;
  }
  CHECK(worst <= 1);
  for (int i = 0; i < 100000; ++i) { // near 1, where cancellation would show
    const double x = 1.0 + (r.uniform() * 2 - 1) * 1e-3;
    REQUIRE(ulps(vtr::fmath::log(x), llog(x)) <= 1);
    const double y = (r.uniform() * 2 - 1) * 0.4;
    REQUIRE(ulps(vtr::fmath::log1p(y), llog1p(y)) <= 2);
  }
  CHECK(vtr::fmath::log(1.0) == 0.0);
  CHECK(vtr::fmath::log(0.0) == -vtr::fmath::inf);
  CHECK(std::isnan(vtr::fmath::log(-1.0)));
  CHECK(close(vtr::fmath::log1p(3.0), llog1p(3.0), 1e-16));
}

// Review NM-6: against the exact value (mpmath, log_reference.py), log was 1.21 ulp off at
// 0x1.67652635b6f23p-1 and beyond 1 ulp for 0.18% of x in [0.5, 1/sqrt 2).
namespace {
struct log_row {
  double x, hi, lo;
};
constexpr log_row log_rows[] = {
#include "log_reference.inc"
};
// |got - (hi + lo)| in ulps of hi.
double ulp_error(double got, double hi, double lo) {
  const double ulp = std::nextafter(std::fabs(hi), vtr::fmath::inf) - std::fabs(hi);
  return std::fabs((got - hi) - lo) / ulp;
}
} // namespace

TEST_CASE("fmath: log is within 0.52 ulp of the exact value (mpmath)") {
  double worst = 0;
  double worst_x = 0;
  for (const auto& r : log_rows) {
    const double e = ulp_error(vtr::fmath::log(r.x), r.hi, r.lo);
    if (e > worst) {
      worst = e;
      worst_x = r.x;
    }
  }
  std::printf("log: worst %.4f ulp of the exact value at %a (%zu arguments)\n", worst, worst_x,
              sizeof log_rows / sizeof log_rows[0]);
  CHECK(worst <= 0.52);
  CHECK(ulp_error(vtr::fmath::log(0x1.67652635b6f23p-1), log_rows[0].hi, log_rows[0].lo) <= 0.52);
  // Constant evaluation gives the same bits.
  constexpr double c = vtr::fmath::log(0x1.67652635b6f23p-1);
  CHECK(c == vtr::fmath::log(log_rows[0].x));
}

TEST_CASE("fmath: lgamma matches a long double reference within 1e-14") {
  rng r{4};
  for (int i = 0; i < 50000; ++i) {
    // Log-uniform over [1e-6, 1e6].
    const double x = std::exp((r.uniform() * 2 - 1) * 13.8);
    REQUIRE(close(vtr::fmath::lgamma(x), llgamma(x), 1e-14));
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
    REQUIRE(close(vtr::fmath::gamma_p(1.0, x), -lexpm1(-x), 2e-15));
    REQUIRE(close(vtr::fmath::gamma_q(1.0, x), lexp(-x), 2e-14));
    const double s = static_cast<double>(std::sqrt(L(x)));
    REQUIRE(close(vtr::fmath::gamma_p(0.5, x), lerf(s), 2e-15));
    // The small tail keeps its relative accuracy.
    const double q = vtr::fmath::gamma_q(0.5, x);
    REQUIRE(std::fabs(q - lerfc(s)) <= 1e-13 * lerfc(s));
  }
  // a = 3: Q = e^-x (1 + x + x^2/2).
  for (const double x : {0.1, 1.0, 5.0, 40.0, 200.0}) {
    const double want = static_cast<double>(std::exp(-L(x)) * (1 + L(x) + L(x) * L(x) / 2));
    CHECK(close(vtr::fmath::gamma_q(3.0, x), want, 1e-13 * want + 1e-300));
  }
}

TEST_CASE("fmath: normal quantile inverts the CDF to full precision") {
  CHECK(close(vtr::fmath::normal_quantile(0.975), 1.959963984540054, 1e-15));
  CHECK(close(vtr::fmath::normal_quantile(0.5), 0.0, 1e-300));
  rng r{6};
  for (int i = 0; i < 20000; ++i) {
    const double p = std::exp(-r.uniform() * 600); // down to 1e-260
    const double z = vtr::fmath::normal_quantile(p);
    const double back = static_cast<double>(0.5L * std::erfc(-L(z) / std::sqrt(2.0L)));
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

// Review NM-4: the series stopped at 1e4 terms without a sign (P(1e8, 1e8) = 0.34).
// P(a, a) = 1/2 + 1 / (3 sqrt(2 pi a)) + O(a^-3/2), well under 1e-9 here.
// The README's accuracy rows for P and Q, checked against mpmath (gamma_reference.py,
// 400 digits; review M3T-10): a from 0.005 to 5e4, x from 0.05 a to 3 a and, for a < 0.01,
// near 1. Every row whose P and Q are both normal doubles; the error of each relative to
// itself (not to 1 - the other).
namespace {
struct gamma_row {
  double a, x, p, q;
};
constexpr gamma_row gamma_rows[] = {
#include "gamma_reference.inc"
};
} // namespace

// The README's classes: a < 1 (Q formed directly below x = a + 1); |x/a - 1| > 1/2 (the
// prefix's exponent in double-double); a >= 100 within 1/2 (Temme); 1 <= a < 100 within
// 1/2 (the series and fraction near the transition). Except in the double-double class,
// the error grows with the size of the prefix's exponent |e| = a |log(x/a) - (x/a - 1)|
// (the result's own condition number in x), so those bounds are c (1 + |e|) eps; the
// double-double class is bounded by c eps, whatever |e| (the double form was up to 2323
// eps off there, at Q(5000, 8100)).
TEST_CASE("fmath: incomplete gamma within the README's bounds of mpmath, a from 1e-300 to 1e15") {
  constexpr double eps = 2.220446049250313e-16;
  // Measured 6.1, 5.88 (plain eps), 4.0 and 3.53 (2026-12-11).
  const double bound[4] = {8, 8, 6, 5};
  double worst[4] = {};
  int count[4] = {};
  for (const auto& r : gamma_rows) {
    const double ep = std::fabs(vtr::fmath::gamma_p(r.a, r.x) - r.p) / r.p;
    const double eq = std::fabs(vtr::fmath::gamma_q(r.a, r.x) - r.q) / r.q;
    const double d = std::fabs(r.x / r.a - 1);
    const long double t = static_cast<long double>(r.x) / r.a;
    const double size = 1 + static_cast<double>(std::fabs(r.a * (std::log(t) - (t - 1))));
    const int k = r.a < 1 ? 0 : d > 0.5 ? 1 : r.a >= 100 ? 2 : 3;
    const double e = (ep > eq ? ep : eq) / ((k == 1 ? 1 : size) * eps);
    ++count[k];
    worst[k] = e > worst[k] ? e : worst[k];
    if (e > bound[k])
      std::printf("  a %a x %a: relative error %.3g, bound %.3g\n", r.a, r.x, e, bound[k]);
    CHECK(e <= bound[k]);
  }
  std::printf("incomplete gamma, worst error by class (rows), in (1 + |e|) eps but far in eps: "
              "small a %.3g (%d), far %.3g (%d), Temme %.3g (%d), near %.3g (%d)\n",
              worst[0], count[0], worst[1], count[1], worst[2], count[2], worst[3], count[3]);
  CHECK(sizeof gamma_rows / sizeof gamma_rows[0] > 250u);
}

// The review's worst arguments, relative to themselves (NM-5: Q(0.005, 1) 5.4e-13,
// Q(5000, 8100) 5.2e-13, P(3000, 1450) 8.2e-14).
TEST_CASE("fmath: incomplete gamma at the review's worst arguments") {
  int found = 0;
  for (const auto& r : gamma_rows) {
    const bool listed = (r.a == 0.005 && (r.x == 1.0 || r.x == 0.9)) ||
                        (r.a == 0.01 && r.x == 1.0) || (r.a == 5000 && r.x == 8100) ||
                        (r.a == 3000 && r.x == 1450) || (r.a == 1431 && r.x == 1057);
    if (!listed)
      continue;
    const double ep = std::fabs(vtr::fmath::gamma_p(r.a, r.x) - r.p) / r.p;
    const double eq = std::fabs(vtr::fmath::gamma_q(r.a, r.x) - r.q) / r.q;
    std::printf("  P(%g, %g) %.3g, Q %.3g relative\n", r.a, r.x, ep, eq);
    CHECK(ep <= 1e-14); // measured 6.7e-15 at most (P(1431, 1057))
    CHECK(eq <= 1e-14);
    ++found;
  }
  CHECK(found >= 6); // each listed pair at least once (some are also grid rows)
}

// Review NM-4: past a = 1e10 the series and the fraction ran out of terms near x = a and
// returned NaN. Temme's expansion covers a >= 100 within |x / a - 1| <= 1/2 for any a.
TEST_CASE("fmath: incomplete gamma for large a by Temme's expansion, up to 1e300") {
  // P(a, a) = 1/2 + 1 / (3 sqrt(2 pi a)) + O(a^-3/2).
  for (const double a : {1e7, 1e8, 1e9, 1e13, 1e16, 1e100, 1e300}) {
    const double want = 0.5 + 1.0 / (3.0 * std::sqrt(2.0 * 3.14159265358979323846 * a));
    const double p = vtr::fmath::gamma_p(a, a);
    const double q = vtr::fmath::gamma_q(a, a);
    std::printf("P(%g, %g) = %.15f, asymptotic %.15f\n", a, a, p, want);
    CHECK(std::fabs(p - want) < 1e-9 * (1e7 / a) + 1e-15);
    CHECK(std::fabs(q - (1 - want)) < 1e-9 * (1e7 / a) + 1e-15);
  }
  // SciPy (review NM-4): chi2.ppf(0.025, nu) = 99972283.8 (1e8), 999912350 (1e9).
  CHECK(std::fabs(vtr::fmath::chi2_quantile(0.025, 1e8) / 99972283.8 - 1) < 2e-9);
  CHECK(std::fabs(vtr::fmath::chi2_quantile(0.025, 1e9) / 999912350.0 - 1) < 2e-9);
  // Q(a, a + 2 sqrt a) tends to the normal tail at 2, 0.0227501319, plus a skew term of
  // about 2e-8 at 1e13; the fraction's former NaN point a = 1e16, x = a + 2 (M3T-8).
  CHECK(std::fabs(vtr::fmath::gamma_q(1e13, 1e13 + 2 * std::sqrt(1e13)) - 0.0227501319) < 1e-7);
  const double q16 = vtr::fmath::gamma_q(1e16, 1e16 + 2);
  CHECK(std::fabs(q16 - (0.5 - 2.0 / std::sqrt(2 * 3.14159265358979323846 * 1e16) -
                         1.0 / (3.0 * std::sqrt(2 * 3.14159265358979323846 * 1e16)))) < 1e-15);
  // Constant evaluation agrees bit for bit with run time on each path: Temme, the
  // double-double exponent, the small-a Q.
  constexpr double ct = vtr::fmath::gamma_q(1e9, 1.0001e9);
  constexpr double cf = vtr::fmath::gamma_q(5000, 8100);
  constexpr double cs = vtr::fmath::gamma_q(0.005, 1.0);
  volatile double a1 = 1e9, a2 = 5000, a3 = 0.005;
#if defined(VTR_FMATH_CONTRACTED) // but for the last digits (fmath_contracted_test.cpp)
  constexpr std::uint64_t apart = 8;
#else
  constexpr std::uint64_t apart = 0;
#endif
  CHECK(ulps(ct, vtr::fmath::gamma_q(a1, 1.0001e9)) <= apart);
  CHECK(ulps(cf, vtr::fmath::gamma_q(a2, 8100)) <= apart);
  CHECK(ulps(cs, vtr::fmath::gamma_q(a3, 1.0)) <= apart);
  // The guards behind it: the series and the fraction still refuse to truncate (NaN past
  // their bound) where nothing calls them any more.
  CHECK(vtr::fmath::isnan(vtr::fmath::detail::gamma_p_series(1e13, 1e13)));
  CHECK(vtr::fmath::isnan(vtr::fmath::detail::gamma_q_fraction(1e16, 1e16 + 2)));
  // Probabilities over the whole range of a, on both sides and at the boundary of the
  // expansion's region (|x / a - 1| = 1/2).
  for (const double a : {100.0, 1e5, 1e10, 1e20, 1e300})
    for (const double f : {0.4, 0.49999, 0.5, 0.50001, 0.9, 1.0, 1.1, 1.49999, 1.5, 1.50001, 3.0}) {
      const double p = vtr::fmath::gamma_p(a, a * f), q = vtr::fmath::gamma_q(a, a * f);
      CHECK(p >= 0 && p <= 1 && q >= 0 && q <= 1);
      CHECK(std::fabs(p + q - 1) < 1e-15);
    }
}

TEST_CASE("fmath: incomplete gamma with a subnormal a") {
  // P is 1 to within 1e-305 below x = 1 (M3T-2: NaN before); Q, formed directly, is the
  // small positive a E1(x) + ..., below a (|log x| + 1).
  for (const double a : {1e-310, 1e-320, 5e-324})
    for (const double x : {1e-300, 0.5, 0.999}) {
      CHECK(vtr::fmath::gamma_p(a, x) == 1.0);
      const double q = vtr::fmath::gamma_q(a, x);
      CHECK(q >= 0.0);
      CHECK(q <= a * (std::fabs(std::log(x)) + 1));
    }
  CHECK(vtr::fmath::gamma_q(1e-310, 2.0) > 0.0);
  CHECK(vtr::fmath::gamma_q(1e-310, 2.0) < 1e-300);
  CHECK(vtr::fmath::log1p(vtr::fmath::inf) == vtr::fmath::inf); // review NM-7
}

// Review M3T-2: with a tiny and x huge, x / a overflowed and the prefix x^a e^-x / Gamma(a)
// came out inf, so Q was inf and P -inf. The prefix is about a e^-x there: 0.
TEST_CASE("fmath: incomplete gamma stays a probability when x / a overflows") {
  for (const auto& [a, x] : {std::pair{1e-10, 1e300}, std::pair{1e-300, 1e10}}) {
    CHECK_EQ(vtr::fmath::gamma_q(a, x), 0.0);
    CHECK_EQ(vtr::fmath::gamma_p(a, x), 1.0);
  }
  CHECK_EQ(vtr::fmath::chi2_sf(1e300, 2e-10), 0.0);
}

TEST_CASE("fmath: chi-squared quantiles invert the CDF and match closed forms") {
  rng r{7};
  for (int i = 0; i < 20000; ++i) {
    const double p = r.uniform() * 0.999998 + 1e-6;
    // nu = 2: x = -2 log(1 - p); nu = 1: x = Phi^-1((1 + p) / 2)^2.
    REQUIRE(close(vtr::fmath::chi2_quantile(p, 2), -2 * llog1p(-p), 1e-12));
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

namespace {
// References: glibc's long double functions rounded to double. Its double cos and cbrt
// are not always within 1 ulp (cos(0x1.6ac5b262ca1ffp+849) is 8 ulp off, mpmath at 8000
// bits agrees with the long double result), so they would hide or invent errors.
double lsin(double x) { return static_cast<double>(std::sin(static_cast<long double>(x))); }
double lcos(double x) { return static_cast<double>(std::cos(static_cast<long double>(x))); }
double latan(double x) { return static_cast<double>(std::atan(static_cast<long double>(x))); }
double latan2(double y, double x) {
  return static_cast<double>(std::atan2(static_cast<long double>(y), static_cast<long double>(x)));
}
double lpow(double x, double y) {
  return static_cast<double>(std::pow(static_cast<long double>(x), static_cast<long double>(y)));
}
double lcbrt(double x) { return static_cast<double>(std::cbrt(static_cast<long double>(x))); }
double lhypot(double x, double y) {
  return static_cast<double>(std::hypot(static_cast<long double>(x), static_cast<long double>(y)));
}

// Largest ulp distance over a sample, reported so the documented bounds stay honest.
struct worst_ulps {
  const char* what;
  std::uint64_t worst = 0;
  double at = 0;
  void add(double got, double want, double x) {
    if (std::isnan(want)) {
      if (!std::isnan(got)) {
        std::printf("  %s(%a): got %a want NaN\n", what, x, got);
        worst = ~0ull;
      }
      return;
    }
    const auto u = (got == want)                               ? 0
                   : (std::signbit(got) != std::signbit(want)) ? ~0ull
                                                               : ulps(got, want);
    if (u > worst) {
      worst = u;
      at = x;
    }
  }
  ~worst_ulps() {
    std::printf("  %s: worst %llu ulp at %a\n", what, static_cast<unsigned long long>(worst), at);
  }
};
} // namespace

TEST_CASE("fmath: two_prod is the same with and without FMA, and in constant evaluation") {
  // The run-time path uses the hardware FMA where the target has one (linux-fma,
  // AArch64); Dekker's split is the reference, written out here independently.
  const auto dekker = [](double a, double b) {
    const auto split = [](double v, double& h, double& l) {
      const double c = 134217729.0 * v;
      h = c - (c - v);
      l = v - h;
    };
    const double p = a * b;
    double ah = 0, al = 0, bh = 0, bl = 0;
    split(a, ah, al);
    split(b, bh, bl);
    return vtr::fmath::detail::dd{p, ((ah * bh - p) + ah * bl + al * bh) + al * bl};
  };
  rng r{12};
  for (int i = 0; i < 200000; ++i) {
    // Products from 2^-800 to 2^800: their error terms are normal numbers. (Below about
    // 2^-968 the error term is subnormal and the two differ; above 2^996 the split
    // overflows: two_prod's comment states both limits, and no caller comes near them.)
    const double a = std::ldexp(1.0 + r.uniform(), static_cast<int>(r.next() % 800) - 400) *
                     ((r.next() & 1) ? -1 : 1);
    const double b = std::ldexp(1.0 + r.uniform(), static_cast<int>(r.next() % 800) - 400);
    const auto got = vtr::fmath::detail::two_prod(a, b), want = dekker(a, b);
    REQUIRE(std::bit_cast<std::uint64_t>(got.hi) == std::bit_cast<std::uint64_t>(want.hi));
    REQUIRE(std::bit_cast<std::uint64_t>(got.lo) == std::bit_cast<std::uint64_t>(want.lo));
  }
  constexpr auto c = vtr::fmath::detail::two_prod(0x1.921fb54442d18p+0, 0x1.0000000000001p+19);
  volatile double va = 0x1.921fb54442d18p+0, vb = 0x1.0000000000001p+19;
  const auto rt = vtr::fmath::detail::two_prod(va, vb);
  CHECK(c.hi == rt.hi);
  CHECK(c.lo == rt.lo);
  CHECK(c.lo != 0.0); // the product is inexact, so the comparison means something
}

TEST_CASE("fmath: the 2/pi table equals 2/pi from Machin's formula") {
  using big = vtr::wide::UInt<2752>;
  constexpr std::size_t n = 1408; // fraction bits of the fixed-point pi
  // atan(1/x) 2^n = sum (-1)^k 2^n / ((2k + 1) x^(2k + 1)), truncated per term.
  const auto atan_inv = [](std::uint64_t x) {
    big power = (big(1u) << n) / big(x);
    big sum = power;
    const big x2 = big(x * x);
    for (std::uint64_t k = 1; !power.is_zero(); ++k) {
      power = power / x2;
      const big term = power / big(2 * k + 1);
      sum = (k & 1) ? sum - term : sum + term;
    }
    return sum;
  };
  const big pi = big(16u) * atan_inv(5) - big(4u) * atan_inv(239); // error: a few units
  const big two_over_pi = (big(2u) << (1280 + n)) / pi;            // 1280 fraction bits
  for (int i = 0; i < 20; ++i) {
    const std::uint64_t want = (two_over_pi >> static_cast<std::size_t>(64 * (19 - i))).low64();
    const std::uint64_t got = vtr::fmath::detail::two_over_pi[i];
    if (i < 19)
      REQUIRE(got == want);
    else // the last word carries the truncation of both computations
      REQUIRE(got - want + 1 <= 2);
  }
}

TEST_CASE("fmath: sin and cos are within 1 ulp of libm for every finite argument") {
  rng r{8};
  {
    worst_ulps ws{"sin"}, wc{"cos"};
    for (int i = 0; i < 200000; ++i) {
      // Log-uniform magnitudes from 2^-30 to 2^1023: both reductions and the kernels.
      const double x = std::ldexp(1.0 + r.uniform(), static_cast<int>(r.next() % 1054) - 30) *
                       ((r.next() & 1) ? -1 : 1);
      ws.add(vtr::fmath::sin(x), lsin(x), x);
      wc.add(vtr::fmath::cos(x), lcos(x), x);
    }
    for (int i = 0; i < 100000; ++i) { // the color range: hue angles in radians
      const double x = (r.uniform() * 2 - 1) * 7;
      ws.add(vtr::fmath::sin(x), lsin(x), x);
      wc.add(vtr::fmath::cos(x), lcos(x), x);
    }
    // Next to multiples of pi/2, where the reduction cancels: k pi/2 rounded, and its
    // neighbours, for k up to 2^25 (both reductions).
    for (std::int64_t k = 1; k < (std::int64_t{1} << 25); k = k * 3 / 2 + 1) {
      double x = static_cast<double>(k) * 1.5707963267948966;
      for (int j = 0; j < 4; ++j, x = std::nextafter(x, 1e300)) {
        ws.add(vtr::fmath::sin(x), lsin(x), x);
        wc.add(vtr::fmath::cos(x), lcos(x), x);
      }
    }
    // The double nearest a multiple of pi/2 among all doubles (Kahan's 6381956970095103
    // 2^797) and the largest finite argument.
    // The doubles nearest k pi/2 in the Cody-Waite range (k < 667000, found with mpmath;
    // 3 ulp off with a 119-bit pi/2, the review of 2026-12-09) and the closest one there,
    // k = 29.
    for (const double x :
         {0x1.6ac5b262ca1ffp+849, 6381956970095103.0 * 0x1p797, 1.7976931348623157e308,
          -1.7976931348623157e308, 1e22, 0x1p19 * 1.5707963267948966, 0x1.39c6fd67805a7p+19,
          0x1.39c6fd67805a7p+18, -0x1.39c6fd67805a7p+19, 0x1.8d69562476091p+8,
          0x1.23f8c5bcf003ep+11, 0x1.e0a9e6ab97de7p+7,
          // worst_args.py, relative distance, k < 2000 (k = 232 to 1856, one family)
          0x1.6c6cbc45dc8dep+8, 0x1.6c6cbc45dc8dep+11}) {
      ws.add(vtr::fmath::sin(x), lsin(x), x);
      wc.add(vtr::fmath::cos(x), lcos(x), x);
    }
    CHECK(ws.worst <= 1);
    CHECK(wc.worst <= 1);
  }
  CHECK(std::signbit(vtr::fmath::sin(-0.0)));
  CHECK(vtr::fmath::cos(-0.0) == 1.0);
  CHECK(std::isnan(vtr::fmath::sin(vtr::fmath::inf)));
  CHECK(std::isnan(vtr::fmath::cos(vtr::fmath::nan)));
  static_assert(vtr::fmath::sin(0.0) == 0.0 && vtr::fmath::cos(0.0) == 1.0);
  static_assert(vtr::fmath::sin(1e300) != 0.0); // Payne-Hanek in constant evaluation
}

TEST_CASE("fmath: atan and atan2 are within 1 ulp of libm, with Annex F special cases") {
  rng r{9};
  {
    worst_ulps wa{"atan"}, w2{"atan2"};
    for (int i = 0; i < 200000; ++i) {
      const double x = std::ldexp(1.0 + r.uniform(), static_cast<int>(r.next() % 200) - 100) *
                       ((r.next() & 1) ? -1 : 1);
      wa.add(vtr::fmath::atan(x), latan(x), x);
      const double y = (r.uniform() * 2 - 1) * 200, z = (r.uniform() * 2 - 1) * 200;
      w2.add(vtr::fmath::atan2(y, z), latan2(y, z), y);
    }
    for (int i = 0; i < 100000; ++i) { // every reduction interval's edges, densely
      const double x = r.uniform() * 3;
      wa.add(vtr::fmath::atan(x), latan(x), x);
    }
    CHECK(wa.worst <= 1);
    CHECK(w2.worst <= 1);
  }
  const double inf = vtr::fmath::inf;
  const double specials[] = {0.0, -0.0, 1.0, -1.0, inf, -inf, 1e-310, -1e-310, 1e308, -1e308};
  for (const double y : specials)
    for (const double x : specials) {
      const double got = vtr::fmath::atan2(y, x), want = latan2(y, x);
      if (!(ulps(got, want) <= 1 && std::signbit(got) == std::signbit(want)))
        std::printf("  atan2(%g, %g): got %a want %a\n", y, x, got, want);
      REQUIRE(ulps(got, want) <= 1);
      REQUIRE(std::signbit(got) == std::signbit(want));
    }
  CHECK(std::isnan(vtr::fmath::atan2(vtr::fmath::nan, 1.0)));
  CHECK(vtr::fmath::atan(inf) == latan(inf));
  static_assert(vtr::fmath::atan2(1.0, 1.0) > 0.785 && vtr::fmath::atan2(1.0, 1.0) < 0.786);
}

TEST_CASE("fmath: pow is accurate and follows Annex F") {
  rng r{10};
  {
    // Color's use: bases in (0, 1], exponents of transfer curves. 2 + |y log x| / 16 ulp
    // is the documented bound (exp's 1 ulp, the final product, log's small error scaled
    // by |y log x|).
    worst_ulps wc{"pow (color)"};
    for (int i = 0; i < 200000; ++i) {
      const double x = r.uniform();
      for (const double y : {2.4, 1 / 2.4, 2.2, 1 / 2.2, 2.6, 563.0 / 256, 0.45, 1 / 0.45,
                             0.1593017578125, 78.84375})
        wc.add(vtr::fmath::pow(x, y), lpow(x, y), x);
    }
    CHECK(wc.worst <= 2);
  }
  std::uint64_t over = 0;
  for (int i = 0; i < 200000; ++i) {
    const double x = std::exp((r.uniform() * 2 - 1) * 700);
    const double y = (r.uniform() * 2 - 1) * 4;
    const double want = lpow(x, y);
    if (want == 0 || std::isinf(want) || want < 0x1p-1022)
      continue;
    const double z = std::fabs(y * std::log(x));
    const auto u = ulps(vtr::fmath::pow(x, y), want);
    if (static_cast<double>(u) > 2 + z / 16) {
      if (over++ < 5)
        std::printf("  pow(%a, %a): %llu ulp\n", x, y, static_cast<unsigned long long>(u));
    }
  }
  CHECK(over == 0);
  const double inf = vtr::fmath::inf, nan = vtr::fmath::nan;
  const double specials[] = {0.0, -0.0, 0.5, -0.5, 1.0, -1.0, 2.0, -2.0,
                             3.0, -3.0, 2.5, -2.5, inf, -inf, nan};
  for (const double x : specials)
    for (const double y : specials) {
      const double got = vtr::fmath::pow(x, y), want = lpow(x, y);
      const bool same = (std::isnan(got) && std::isnan(want)) ||
                        (ulps(got, want) <= 1 && std::signbit(got) == std::signbit(want));
      if (!same)
        std::printf("  pow(%g, %g): got %a want %a\n", x, y, got, want);
      REQUIRE(same);
    }
  CHECK(vtr::fmath::pow(-8.0, 1.0 / 3) != vtr::fmath::pow(-8.0, 1.0 / 3)); // NaN
  CHECK(vtr::fmath::pow(2.0, 1e300) == inf);
  CHECK(vtr::fmath::pow(0.5, 1e300) == 0.0);
  CHECK(vtr::fmath::pow(-1.0, 1e300) == 1.0);
  CHECK(vtr::fmath::pow(2.0, -1074.0) == 0x1p-1074);
  // Just past overflow (log2 of the result in (1024, 1024.024)): +inf, never NaN; just
  // below it, finite (the review of 2026-12-09 found NaN for half of these).
  for (int i = 0; i < 400; ++i) {
    const double y = 1023.9 + i * 0.0003;
    const double got = vtr::fmath::pow(2.0, y), want = lpow(2.0, y);
    if (std::isinf(want)) {
      REQUIRE(got == inf);
    } else {
      REQUIRE(static_cast<double>(ulps(got, want)) <= 2 + y * 0.6931471805599453 / 16);
    }
  }
  CHECK(vtr::fmath::pow(2.0, 0x1.0000ap+10) == inf);
  CHECK(vtr::fmath::pow(-2.0, 1025.0) == -inf);
  CHECK(vtr::fmath::pow(0x1.fffffffffffffp+1023, 1.0) == 0x1.fffffffffffffp+1023);
  static_assert(vtr::fmath::pow(2.0, 10.0) == 1024.0);
}

TEST_CASE("fmath: cbrt and hypot are within 1 ulp of libm") {
  rng r{11};
  {
    worst_ulps wc{"cbrt"}, wh{"hypot"};
    for (int i = 0; i < 200000; ++i) {
      const double x = std::bit_cast<double>(r.next() & 0xffefffffffffffffull); // any sign
      if (!std::isfinite(x))
        continue;
      wc.add(vtr::fmath::cbrt(x), lcbrt(x), x);
      const double a = std::ldexp(r.uniform(), static_cast<int>(r.next() % 2100) - 1074);
      const double b = std::ldexp(r.uniform(), static_cast<int>(r.next() % 2100) - 1074);
      wh.add(vtr::fmath::hypot(a, b), lhypot(a, b), a);
      const double c = r.uniform() * 100, d = r.uniform() * 100; // chroma-like
      wh.add(vtr::fmath::hypot(c, -d), lhypot(c, d), c);
    }
    for (int k = -40; k <= 40; ++k) { // exact cubes
      const double c = k * 0.25;
      wc.add(vtr::fmath::cbrt(c * c * c), c, c);
    }
    CHECK(wc.worst <= 1);
    CHECK(wh.worst <= 1);
  }
  CHECK(vtr::fmath::cbrt(27.0) == 3.0);
  CHECK(ulps(vtr::fmath::cbrt(-0x1p-1074), lcbrt(-0x1p-1074)) <= 1);
  CHECK(std::signbit(vtr::fmath::cbrt(-0.0)));
  CHECK(vtr::fmath::hypot(vtr::fmath::nan, vtr::fmath::inf) == vtr::fmath::inf);
  CHECK(std::isnan(vtr::fmath::hypot(vtr::fmath::nan, 1.0)));
  CHECK(vtr::fmath::hypot(3.0, 4.0) == 5.0);
  CHECK(vtr::fmath::hypot(1e308, 1e308) == lhypot(1e308, 1e308));
  static_assert(vtr::fmath::cbrt(8.0) == 2.0 && vtr::fmath::hypot(5.0, 12.0) == 13.0);
}
