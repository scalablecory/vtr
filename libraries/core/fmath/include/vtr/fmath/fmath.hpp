// Freestanding double-precision math (decision 0032): what the estimators need from libm,
// for builds that have none.
//
//   sqrt         correctly rounded (round to nearest even), from an exact integer root
//   exp          within 1 ulp (tested against the host libm)
//   log          within 0.52 ulp of the exact value (tested against mpmath)
//   expm1, log1p accurate near zero
//   lgamma       x > 0; absolute error below 1e-14 (relative where |lgamma| > 1)
//   gamma_p/q    regularized incomplete gamma P(a, x), Q(a, x) = 1 - P, each computed
//                directly (no cancellation in the tail that is small), for any a > 0
//                (Temme's uniform expansion for a >= 100 near x = a)
//   normal_cdf, normal_quantile
//   chi2_cdf, chi2_quantile   the chi-squared distribution with nu > 0 degrees of freedom
//   pow          C99 Annex F special cases; exp(y log x) with log x in double-double
//   cbrt, hypot  within 1 ulp (a Newton step on a double-double residual)
//   sin, cos     within 1 ulp for every finite argument (Payne-Hanek reduction above 2^19)
//   atan, atan2  within 1 ulp; atan2 with Annex F signed zeros and infinities
//   (added for color, decision 0033)
//
// "Within n ulp": of the correctly rounded result (the reference rounded to double); the
// error against the exact value can be half an ulp more (README; review M3T-14).
// No errno, no exceptions, no global state, no allocation. Every iteration has a bound.
// Arguments outside a function's domain return NaN.
#pragma once

#include <bit>
#include <cstdint>
#include <limits>

#include <vtr/wide/wide.hpp>

namespace vtr::fmath {

inline constexpr double nan = std::numeric_limits<double>::quiet_NaN();
inline constexpr double inf = std::numeric_limits<double>::infinity();
inline constexpr double ln2 = 0.693147180559945309417232121458176568;
inline constexpr double pi = 3.14159265358979323846264338327950288;

constexpr bool isnan(double x) noexcept { return x != x; }
constexpr bool isinf(double x) noexcept { return x == inf || x == -inf; }
constexpr bool isfinite(double x) noexcept { return !isnan(x) && !isinf(x); }
constexpr double fabs(double x) noexcept {
  return std::bit_cast<double>(std::bit_cast<std::uint64_t>(x) & ~(std::uint64_t{1} << 63));
}

namespace detail {

constexpr std::uint64_t frac_mask = (std::uint64_t{1} << 52) - 1;

// 2^k for k in [-1022, 1023], exactly.
constexpr double pow2(int k) noexcept {
  return std::bit_cast<double>(static_cast<std::uint64_t>(k + 1023) << 52);
}

// x * 2^k for any k, with one rounding at most (only when the result is subnormal).
constexpr double ldexp(double x, int k) noexcept {
  while (k > 1023) {
    x *= pow2(1023);
    k -= 1023;
    if (isinf(x))
      return x;
  }
  while (k < -1022) {
    // Step down in parts that keep x normal until the last one.
    if (k < -1022 - 53) {
      x *= pow2(-1022);
      k += 1022;
    } else {
      x *= pow2(k + 53);
      x *= pow2(-53);
      return x;
    }
    if (x == 0)
      return x;
  }
  return x * pow2(k);
}

// Splits finite nonzero |x| into m * 2^e with m a 53-bit integer (bit 52 set).
constexpr void decompose(double x, std::uint64_t& m, int& e) noexcept {
  const std::uint64_t b = std::bit_cast<std::uint64_t>(x);
  const int be = static_cast<int>((b >> 52) & 0x7ff);
  m = b & frac_mask;
  if (be == 0) { // subnormal
    e = -1074;
    while ((m & (std::uint64_t{1} << 52)) == 0) {
      m <<= 1;
      --e;
    }
  } else {
    m |= std::uint64_t{1} << 52;
    e = be - 1075;
  }
}

// ln 2 split so k * ln2_hi is exact for |k| < 2^11.
inline constexpr double ln2_hi = 6.93147180369123816490e-01;
inline constexpr double ln2_lo = 1.90821492927058770002e-10;

} // namespace detail

constexpr double sqrt(double x) noexcept {
  if (isnan(x) || x == 0 || x == inf)
    return x; // keeps -0
  if (x < 0)
    return nan;
  std::uint64_t m;
  int e;
  detail::decompose(x, m, e);
  if (e & 1) { // make the exponent even: x = m 2^e, e even
    m <<= 1;
    e -= 1;
  }
  // M = m 2^sh with sh even and M in [2^108, 2^110): its root has 55 bits.
  int sh = 108 - (static_cast<int>(std::bit_width(m)) - 1);
  if (sh & 1)
    ++sh;
  const wide::UInt<128> big = wide::UInt<128>(m) << static_cast<std::size_t>(sh);
  const wide::UInt<128> r = wide::isqrt(big);
  const bool exact = r * r == big;
  std::uint64_t root = r.low64(); // < 2^55
  int exp2 = (e - sh) / 2;        // sqrt(x) = root * 2^exp2 (plus the remainder)
  // Round 55 bits to 53: guard bit, then sticky (bit 0 and the remainder).
  std::uint64_t q = root >> 2;
  const bool guard = (root >> 1) & 1;
  const bool sticky = (root & 1) || !exact;
  if (guard && (sticky || (q & 1)))
    ++q;
  exp2 += 2;
  if (q >> 53) { // rounding carried into a 54th bit
    q >>= 1;
    ++exp2;
  }
  // q has bit 52 set; the value is q 2^exp2, always normal for a sqrt.
  return std::bit_cast<double>((static_cast<std::uint64_t>(exp2 + 52 + 1023) << 52) |
                               (q & detail::frac_mask));
}

// e^r - 1 for |r| <= 1, by its Taylor series: r + (r^2/2 + r^3 P(r)), where only the
// small parenthesized part carries rounding error, so the result is within about 1 ulp.
// P has terms to r^17/20! (error below 2e-19 relative at |r| = 1).
namespace detail {
constexpr double expm1_small(double r) noexcept {
  double p = 0.0;
  double inv_fact = 1.0; // 1/k!, built up exactly enough (each step one rounding)
  double coef[18]{};
  for (int k = 1; k <= 20; ++k) {
    inv_fact /= k;
    if (k >= 3)
      coef[k - 3] = inv_fact;
  }
  for (int k = 17; k >= 0; --k)
    p = p * r + coef[k];
  const double hr = 0.5 * r;
  return r + (r * hr + r * r * r * p);
}
} // namespace detail

constexpr double exp(double x) noexcept {
  if (isnan(x))
    return x;
  if (x > 709.782712893383996843)
    return inf;
  if (x < -745.133219101941108420)
    return 0.0;
  const double t = x * (1.0 / ln2);
  const int k = static_cast<int>(t < 0 ? t - 0.5 : t + 0.5);
  const double r = (x - k * detail::ln2_hi) - k * detail::ln2_lo;
  const double y = 1.0 + detail::expm1_small(r);
  return detail::ldexp(y, k);
}

constexpr double expm1(double x) noexcept {
  if (isnan(x) || x == 0.0) // a zero keeps its sign (C99 F.10.3.3; M3 review M3T-15)
    return x;
  if (fabs(x) <= 1.0)
    return detail::expm1_small(x);
  if (x < -40)
    return -1.0;
  return exp(x) - 1.0;
}

namespace detail {
// log(1 + f) for f in [sqrt(1/2) - 1, sqrt(2) - 1]: with s = f / (2 + f),
// log(1 + f) = 2 atanh(s) = f - s (f - T), T = 2 s^2/3 + 2 s^4/5 + ...
constexpr double log1p_reduced(double f) noexcept {
  const double s = f / (2.0 + f);
  const double z = s * s;
  double t = 0.0;
  for (int k = 25; k >= 3; k -= 2) // |s| <= 0.1716: z^12 < 1e-18
    t = z * (2.0 / k + t);
  return f - s * (f - t);
}

// Double-double arithmetic: a value hi + lo with |lo| <= ulp(hi) / 2. The products below
// are exact whether or not the compiler contracts them into fused multiply-adds.
struct dd {
  double hi;
  double lo;
};
constexpr dd two_sum(double a, double b) noexcept {
  const double s = a + b;
  const double bb = s - a;
  return {s, (a - (s - bb)) + (b - bb)};
}
constexpr dd fast_two_sum(double a, double b) noexcept { // |a| >= |b| or a == 0
  const double s = a + b;
  return {s, b - (s - a)};
}
// Dekker: a = h + l with h of 26 bits; |a| below 2^995.
constexpr void split(double a, double& h, double& l) noexcept {
  const double c = 134217729.0 * a; // 2^27 + 1
  h = c - (c - a);
  l = a - h;
}
// a * b = hi + lo exactly. With a hardware FMA the error term is fma(a, b, -p) (two
// instructions instead of seventeen); without one, Dekker's split. Both are exact, so the
// result is the same bit for bit on every target, at run time and in constant
// evaluation, for operands whose split does not overflow (|a|, |b| < 2^996) and whose
// product's error is not below the subnormal range: every use here (reduction constants
// times n < 2^20, a reduced argument, the incomplete gamma's a below 2^995 times a
// logarithm or a quotient near x / a) is far inside both.
constexpr dd two_prod(double a, double b) noexcept {
  const double p = a * b;
#if defined(__FMA__) || defined(__ARM_FEATURE_FMA)
  if !consteval {
    return {p, __builtin_fma(a, b, -p)};
  }
#endif
  double ah = 0, al = 0, bh = 0, bl = 0;
  split(a, ah, al);
  split(b, bh, bl);
  return {p, ((ah * bh - p) + ah * bl + al * bh) + al * bl};
}

struct coefficients11 {
  double c[11];
};
inline constexpr coefficients11 atanh_coefficients = [] { // 2 / j, j = 3, 5, .., 25
  coefficients11 t{};
  for (int i = 0; i < 11; ++i)
    t.c[i] = 2.0 / (2 * i + 3);
  return t;
}();

// log x as a double-double for finite x > 0, relative error about 2^-60: log x =
// k ln 2 + 2 atanh(s), s = f / (2 + f) carried in double-double, so only the small
// s^3 terms are rounded to double.
constexpr dd log_dd(double x) noexcept {
  std::uint64_t m = 0;
  int e = 0;
  decompose(x, m, e);
  // x = (m / 2^52) 2^(e + 52), mantissa in [1, 2); fold to [sqrt(1/2), sqrt(2)).
  double mant = std::bit_cast<double>((std::uint64_t{1023} << 52) | (m & frac_mask));
  int k = e + 52;
  if (mant > 1.41421356237309504880) {
    mant *= 0.5;
    ++k;
  }
  const double f = mant - 1.0; // exact
  const dd d = two_sum(2.0, f);
  const double q = f / d.hi;
  const dd qd = two_prod(q, d.hi);
  const double s_lo = (((f - qd.hi) - qd.lo) - q * d.lo) / d.hi;
  const double z = q * q;
  double t = 0.0;
  for (int i = 10; i >= 0; --i) // j = 2i + 3 from 25 down to 3
    t = z * (atanh_coefficients.c[i] + t);
  const dd a = two_sum(k * ln2_hi, 2.0 * q);
  return fast_two_sum(a.hi, a.lo + (2.0 * s_lo + q * t + k * ln2_lo));
}
} // namespace detail

// The double-double logarithm rounded once: within about 0.52 ulp of the exact value
// (review NM-6: the double-only form carried the reduced log's rounding into results
// near -0.4 and reached 1.21 ulp).
constexpr double log(double x) noexcept {
  if (isnan(x) || x == inf)
    return x;
  if (x < 0)
    return nan;
  if (x == 0)
    return -inf;
  return detail::log_dd(x).hi; // hi is hi + lo rounded to nearest
}

constexpr double log1p(double x) noexcept {
  if (isnan(x))
    return x;
  if (x < -1)
    return nan;
  if (x == -1)
    return -inf;
  if (x == inf) // (u - 1 - x) / u would be NaN (review NM-7)
    return inf;
  if (x > -0.29 && x < 0.41)
    return detail::log1p_reduced(x);
  // 1 + x rounded, with the rounding error added back to first order.
  const double u = 1.0 + x;
  return log(u) - ((u - 1.0) - x) / u;
}

namespace detail {

inline constexpr double half_log_2pi = 0.918938533204672741780329736406;
inline constexpr double euler_gamma = 0.577215664901532860606512090082;

// Stirling's remainder lgamma(x) - ((x - 1/2) log x - x + log sqrt(2 pi)) for x >= 12:
// 1/(12x) - 1/(360x^3) + ... + 1/(156x^13), error below 1e-18 there.
constexpr double stirling_tail(double x) noexcept {
  const double z = 1.0 / x;
  const double z2 = z * z;
  return z * (1.0 / 12 +
              z2 * (-1.0 / 360 +
                    z2 * (1.0 / 1260 +
                          z2 * (-1.0 / 1680 +
                                z2 * (1.0 / 1188 + z2 * (-691.0 / 360360 + z2 * (1.0 / 156)))))));
}

// zeta(k) - 1 for k = 2 .. 27: k <= 5 from the known constants, above by direct sums with
// an Euler-Maclaurin tail (error below 1e-20, computed at compile time).
struct zeta_table {
  double v[28]{};
  constexpr zeta_table() {
    v[2] = 0.6449340668482264365; // pi^2/6 - 1
    v[3] = 0.2020569031595942854; // Apery's constant - 1
    v[4] = 0.0823232337111381915; // pi^4/90 - 1
    v[5] = 0.0369277551433699263;
    constexpr int n_max = 64;
    for (int k = 6; k < 28; ++k) {
      double s = 0.0;
      for (int n = n_max; n >= 2; --n) {
        double t = 1.0;
        for (int i = 0; i < k; ++i)
          t /= n;
        s += t;
      }
      double nk = 1.0; // n_max^-k
      for (int i = 0; i < k; ++i)
        nk /= n_max;
      // sum_{n > N} n^-k ~ N^(1-k)/(k-1) - N^-k/2 + k N^(-k-1)/12
      s += nk * n_max / (k - 1) - nk / 2 + k * nk / n_max / 12;
      v[k] = s;
    }
  }
};
inline constexpr zeta_table zeta_minus_one{};

// lgamma(2 + z) for |z| <= 1/2: (1 - gamma) z + sum_{k>=2} (-1)^k (zeta(k) - 1) z^k / k.
// Terms fall as 4^-k; 26 of them reach 1e-18. Accurate near the zero at z = 0.
constexpr double lgamma_near_two(double z) noexcept {
  double s = 0.0;
  for (int k = 27; k >= 2; --k)
    s = s * z + ((k % 2 == 0) ? 1.0 : -1.0) * zeta_minus_one.v[k] / k;
  return z * ((1.0 - euler_gamma) + z * s);
}

} // namespace detail

// log Gamma(x) for x > 0. Absolute error about 1e-16 below 12 (relative near the zeros
// at 1 and 2 as well), relative about 1e-16 above.
constexpr double lgamma(double x) noexcept {
  if (isnan(x) || x == inf)
    return x;
  if (x <= 0)
    return nan;
  if (x >= 12.0)
    return (x - 0.5) * log(x) - x + detail::half_log_2pi + detail::stirling_tail(x);
  if (x < 1.5) {
    // lgamma(x) = lgamma(x + 1) - log x, once or twice.
    if (x < 0.5)
      return detail::lgamma_near_two(x) - log(x) - log1p(x); // x + 2 in [2, 2.5)
    return detail::lgamma_near_two(x - 1.0) - log(x);
  }
  if (x <= 2.5)
    return detail::lgamma_near_two(x - 2.0);
  // 2.5 < x < 12: lgamma(x) = lgamma(y) + log((y)(y+1)...(x-1)), y in (1.5, 2.5].
  double y = x;
  double prod = 1.0;
  while (y > 2.5) {
    y -= 1.0;
    prod *= y;
  }
  return detail::lgamma_near_two(y - 2.0) + log(prod);
}

constexpr double gamma_q(double a, double x) noexcept;

namespace detail {
// Near x = a both the series and the fraction need about 9 sqrt(a) terms; they run only
// where that is below about 90 (a < 100, or x more than a / 2 from a, where each term
// shrinks by a factor of at least 1.5), Temme's expansion taking the rest. The bound
// is a guard: a sum that did not converge is NaN, never a truncated value (review NM-4:
// the old cap of 1e4 gave P(1e8, 1e8) = 0.34 without a sign).
inline constexpr int max_iterations = 1'000'000;
inline constexpr double eps = 2.220446049250313e-16;

// lgamma(a) - Stirling's approximation, for any a > 0: the series above 12, below by
// stirlerr(c) = stirlerr(c + 1) + (c + 1/2) log1p(1/c) - 1, whose terms carry an absolute
// error of about 1e-16 each (no large cancellation).
constexpr double stirling_error(double a) noexcept {
  if (a >= 12.0)
    return stirling_tail(a);
  if (a < 1e-8) // 1/a overflows the recurrence's precision; the direct form is fine here
    return lgamma(a) - ((a - 0.5) * log(a) - a + half_log_2pi);
  int n = 0;
  while (a + n < 12.0)
    ++n;
  double s = stirling_tail(a + n);
  for (int k = n - 1; k >= 0; --k) {
    const double c = a + k;
    s += (c + 0.5) * log1p(1.0 / c) - 1.0;
  }
  return s;
}

// log1p(t) - t for |t| <= 1/2, without cancellation: with s = t / (2 + t),
// log1p(t) - t = -s t + 2 s^3 (1/3 + s^2/5 + s^4/7 + ...).
constexpr double log1pmx_small(double t) noexcept {
  const double s = t / (2.0 + t);
  const double z = s * s;
  double r = 0.0;
  for (int k = 31; k >= 3; k -= 2)
    r = r * z + 1.0 / k;
  return -s * t + 2.0 * s * z * r;
}

// lgamma(1 + a) for 0 < a < 1.5, accurate relative to itself near its zero at a = 0
// (about -euler_gamma a there).
constexpr double lgamma1p(double a) noexcept {
  return a <= 0.5 ? lgamma_near_two(a) - log1p(a) : lgamma_near_two(a - 1.0);
}

// a (log(x / a) - (x / a - 1)) for |x / a - 1| > 1/2, as a double-double: log(x / a) is
// the double-double log of the rounded quotient q plus the quotient's remainder
// (x - q a) / x, and both products and the difference x - a are carried exactly, so
// the large terms a log(x / a) and x - a cancel without losing about |a log(x / a)|
// ulps (review NM-5: 5.2e-13 at Q(5000, 8100)). Needs a below 2^995 and x / a normal;
// the caller falls back to the double form outside.
constexpr dd gamma_exponent_dd(double a, double x) noexcept {
  const double q = x / a;
  const dd qa = two_prod(q, a);
  const double rem = (x - qa.hi) - qa.lo; // x - q a, exact but for one rounding
  const dd lq = log_dd(q);
  const dd l = fast_two_sum(lq.hi, lq.lo + rem / x);
  const dd al = two_prod(a, l.hi);
  const dd d = two_sum(x, -a);
  const dd s = two_sum(al.hi, -d.hi);
  return fast_two_sum(s.hi, s.lo + ((al.lo + a * l.lo) - d.lo));
}

// x^a e^-x / Gamma(a).
//  - a < 1: a exp(a log x - x - lgamma(1 + a)), no term large but x (whose size is the
//    condition number of the result in x anyway).
//  - otherwise (x/a)^a e^(a-x) sqrt(a / 2pi) e^-stirlerr(a), the exponent
//    a (log(x/a) - (x/a - 1)) formed without the cancellation of a log x - x - lgamma(a):
//    by the log1pmx series within |x / a - 1| <= 1/2, in double-double beyond.
constexpr double gamma_prefix(double a, double x) noexcept {
  if (a < 1.0)
    return a * exp(a * log(x) - x - lgamma1p(a));
  const double t = (x - a) / a;
  if (fabs(t) <= 0.5)
    return exp(a * log1pmx_small(t)) * sqrt(a / (2.0 * pi)) * exp(-stirling_error(a));
  const double scale = sqrt(a / (2.0 * pi)) * exp(-stirling_error(a));
  const double q = x / a;
  if (a < 0x1p995 && q >= 0x1p-1022 && q < inf) {
    const dd e = gamma_exponent_dd(a, x);
    return exp(e.hi) * (1.0 + e.lo) * scale;
  }
  // x / a overflows or is subnormal (log x - log a is still finite: review M3T-2), or a is
  // above 2^995: e is then below -0.09 a or -700, and the prefix is 0 or nearly so.
  const double lq = q == inf || q < 0x1p-1022 ? log(x) - log(a) : log(q);
  return exp(a * lq - (x - a)) * scale;
}

// Q(a, x) for a < 1 and x < a + 1 (so x < 2), formed directly instead of as 1 - P, which
// loses the small tail's digits when a is small (review NM-5: 5.4e-13 at Q(0.005, 1)):
// with u = a log x - lgamma(1 + a), x^a / Gamma(a + 1) = e^u and
//   Q = -expm1(u) - a e^u sum_{n >= 1} (-x)^n / (n! (a + n)).
// Both parts are of the order of a when a is small; the sum's terms fall as x^n / n!.
constexpr double gamma_q_small_a(double a, double x) noexcept {
  const double u = a * log(x) - lgamma1p(a);
  double term = 1.0; // (-x)^n / n!
  double sum = 0.0;
  for (int n = 1; n < 40; ++n) { // x < 2: 2^40 / 40! is below 1e-35
    term *= -x / n;
    sum += term / (a + n);
  }
  return -expm1(u) - a * exp(u) * sum;
}
// P(a, x) by its power series; converges fast for x < a + 1.
constexpr double gamma_p_series(double a, double x) noexcept {
  // A subnormal a: 1/a overflows, and P = 1 - a E1(x) + ... is 1 to within 1e-305 at
  // every representable x < a + 1 (review M3T-2: NaN before).
  if (a < 0x1p-1022)
    return 1.0;
  double term = 1.0 / a;
  double sum = term;
  bool converged = false;
  for (int n = 1; n < max_iterations && !converged; ++n) {
    term *= x / (a + n);
    sum += term;
    converged = fabs(term) < fabs(sum) * eps * 0.5;
  }
  return converged ? sum * gamma_prefix(a, x) : nan;
}
// Q(a, x) by Legendre's continued fraction (modified Lentz); for x >= a + 1.
constexpr double gamma_q_fraction(double a, double x) noexcept {
  constexpr double tiny = 1e-300;
  double b = x + 1.0 - a;
  double c = 1.0 / tiny;
  double d = 1.0 / b;
  double h = d;
  bool converged = false;
  for (int n = 1; n < max_iterations && !converged; ++n) {
    const double an = -n * (n - a);
    b += 2.0;
    d = an * d + b;
    if (fabs(d) < tiny)
      d = tiny;
    c = b + an / c;
    if (fabs(c) < tiny)
      c = tiny;
    d = 1.0 / d;
    const double delta = d * c;
    h *= delta;
    converged = fabs(delta - 1.0) < eps;
  }
  return converged ? gamma_prefix(a, x) * h : nan;
}

// Taylor coefficients d[k][n] of Temme's c_k(eta) = sum_n d[k][n] eta^n, k = 0 .. 8,
// computed in exact rationals by tests/temme_coefficients.py (which checks the expansion
// against mpmath) and rounded to double; one row per k, as the script prints them.
inline constexpr int temme_terms = 9;
inline constexpr int temme_degree = 24;
// clang-format off
inline constexpr double temme_coefficients[temme_terms][temme_degree] = {
{-0x1.5555555555555p-2, 0x1.5555555555555p-4, -0x1.e573ac901e574p-7, 0x1.2f684bda12f68p-10, 0x1.71de3a556c734p-12, -0x1.76e06fec7273bp-13, 0x1.48c5892f7cd83p-15, -0x1.255370652afc1p-19, -0x1.f1b22f594c6b5p-20, 0x1.bd6d21e4b4109p-21, -0x1.7b5f9a2d0465cp-23, 0x1.ccf5ceb7f0d9fp-28, 0x1.6097d55c37c1cp-27, -0x1.2d2197c7a2faap-28, 0x1.f6e66d24d5c8ap-31, -0x1.c0d9b6edf2b0bp-36, -0x1.0070a87340428p-34, 0x1.ac9475c463659p-36, -0x1.61ca701fd754ap-38, 0x1.ef98008f5eec2p-44, 0x1.7ba0759769d7cp-42, -0x1.3989bebb193c0p-43, 0x1.0104fc4369a3cp-45, -0x1.283fe7950ad7bp-51},
{-0x1.e573ac901e574p-10, -0x1.c71c71c71c71cp-9, 0x1.5ac056b015ac0p-9, -0x1.0394f6f09e723p-10, 0x1.af83440e53dbcp-13, -0x1.af83440e53dbcp-22, -0x1.2fa4ae89e5af0p-16, 0x1.00a9cabd6b83ep-17, -0x1.b0bdfcc629cbap-20, 0x1.3f59230a8357cp-28, 0x1.280f2cde3f847p-23, -0x1.ee23d0cba8aeep-25, 0x1.9aa7a30de114cp-27, -0x1.349fbca3a377bp-36, -0x1.1564ecff73d58p-30, 0x1.c9b434bf3c34ep-32, -0x1.78a5056f8ce45p-34, 0x1.113e3a466db9ep-44, 0x1.f8041c5540ea2p-38, -0x1.9ccf2fab4608bp-39, 0x1.519580a10cd82p-41, -0x1.f3b7a5dcd1851p-53, -0x1.c068b448455eap-45, 0x1.6d8a9ef5c1827p-46},
{0x1.0ee643b990ee6p-8, -0x1.5f7268edab4c8p-9, 0x1.948b0fcd6e9e0p-11, 0x1.0db20a88f4696p-19, -0x1.c253efaa1a932p-14, 0x1.bbf43daf4fe53p-15, -0x1.ac2d05890f2c3p-17, 0x1.26154ae39151dp-25, 0x1.7058929663937p-20, -0x1.522cb05171911p-21, 0x1.32ac81c15d3d7p-23, -0x1.c24bd0e740a6cp-33, -0x1.e437343a46f5dp-27, 0x1.ac0d455e25360p-28, -0x1.77c5829460139p-30, 0x1.0962774f638bbp-40, 0x1.1b1056c188672p-33, -0x1.e9778dbc61371p-35, 0x1.a55da34225759p-37, -0x1.2c681309d6007p-48, -0x1.33f39f65c6eeep-40, 0x1.0675f56b95f3bp-41, -0x1.be16182b001e8p-44, 0x1.5d3b42a398b8fp-56},
{0x1.547d93b34e2b6p-11, 0x1.e13ce465fa859p-13, -0x1.ebfb188b7ca00p-12, 0x1.18b9b5bf2d984p-12, -0x1.3d2a3a29b5d9dp-14, -0x1.0152a1871f27ap-22, 0x1.73df462204ef4p-17, -0x1.7cd6f27b3f020p-18, 0x1.7e0201539310ep-20, -0x1.ea23269c140a7p-36, -0x1.6c2dcffbefeefp-23, 0x1.5bde8ef4c4dc7p-24, -0x1.4853ced169327p-26, 0x1.50c3f0dd501ebp-39, 0x1.1b66a39794ba9p-29, -0x1.040c53b2491f0p-30, 0x1.d9b15465daec1p-33, -0x1.f46057e1c9d1fp-47, -0x1.812d3d94d533bp-36, 0x1.587d7a7c1a668p-37, -0x1.328e9df2eb8b6p-39, 0x1.1e54cdbaa3443p-54, 0x1.def3f46a086e5p-43, -0x1.a4d8ed36b49dcp-44},
{-0x1.c3e0b02da7bf9p-11, 0x1.9b0ff6874f2c4p-11, -0x1.3999a85a4237ap-12, -0x1.88f2ae1def9d0p-20, 0x1.16908b48ce058p-14, -0x1.4ce3fd902bcadp-15, 0x1.7db4c02846e81p-17, 0x1.13b3c5b7cb45ep-32, -0x1.c71c074985d3fp-20, 0x1.de37d9f09164cp-21, -0x1.ec676cf33153cp-23, 0x1.041515bab6adap-35, 0x1.efe94304ac16bp-26, -0x1.e78e449f4e3bep-27, 0x1.d9a9f1a8b7696p-29, -0x1.033ba70791e5ep-42, -0x1.b14f212618752p-32, 0x1.9911dbca7ce93p-33, -0x1.7f2fac5e22aaep-35, 0x1.7088090f49aabp-50, 0x1.49465337812c4p-38, -0x1.2e7ac3cc20208p-39, 0x1.14577d11fe2b7p-41, -0x1.d3b49b9fd2152p-58},
{-0x1.6128ac5a4fa71p-12, -0x1.247604839c038p-14, 0x1.22be87360ef1fp-12, -0x1.a2042c5148e27p-13, 0x1.1d1e9cb24760bp-14, 0x1.30bdcf208080ep-23, -0x1.c823fc1b3cc36p-17, 0x1.0d0e229150428p-17, -0x1.338eb19652fd9p-19, -0x1.659cfde0bb2ebp-32, 0x1.741504e5c87c2p-22, -0x1.8c267becd0c0fp-23, 0x1.9e630225a095bp-25, -0x1.4411c5ac40e35p-46, -0x1.b15bbf334c8c3p-28, 0x1.b2a3adb58623dp-29, -0x1.af0f32d677057p-31, 0x1.762c060bd9bdap-48, 0x1.9b9c5831849dcp-34, -0x1.8d0152b8692bap-35, 0x1.7bf5ea6674b5fp-37, -0x1.51bfdafa33430p-55, -0x1.54d6b090f18dbp-40, 0x1.3fcc249cb50d9p-41},
{0x1.168ef1b0931c8p-11, -0x1.36773bdb97b48p-11, 0x1.1c0950d3ecb9dp-12, 0x1.a8411da6cab49p-21, -0x1.5600945495b37p-14, 0x1.d6bdf83130dc1p-15, -0x1.3382f4cf48618p-16, -0x1.a74243fa27729p-29, 0x1.d115d4f5dcc68p-19, -0x1.10587854fcb37p-19, 0x1.36c8903447d35p-21, 0x1.074e709bf4b8bp-42, -0x1.7b2f7de505322p-24, 0x1.9778c6d79bcc1p-25, -0x1.af0ea334cc20ep-27, 0x1.858ba968e7d04p-44, 0x1.cf0f99fa070bcp-30, -0x1.d77155071f99bp-31, 0x1.daf3327a51b54p-33, -0x1.b6df73b581619p-51, -0x1.d4a717ac2b965p-36, 0x1.cbb55e3e29ba5p-37, -0x1.bf888fe9ca81cp-39, 0x1.5b9bd2acc211fp-58},
{0x1.691879c01efb4p-12, 0x1.b1d75d3346711p-15, -0x1.5f3385098cebfp-12, 0x1.26eeb5ece1d9fp-12, -0x1.cc642787368cep-14, -0x1.119c70312e0a2p-23, 0x1.d179830b113abp-16, -0x1.3269164e3e304p-16, 0x1.8467d794bd7f2p-18, 0x1.0f82da50cdaeep-31, -0x1.1c6acec59f442p-20, 0x1.4b12ad51452d5p-21, -0x1.7929779607d63p-23, -0x1.6d32eed259534p-40, 0x1.cf11fbdf49e99p-26, -0x1.f4e88c5d1cae1p-27, 0x1.0b2830e4dfce1p-28, -0x1.65f59322ddf56p-55, -0x1.24e8da0f96246p-31, 0x1.2daf0a8add2abp-32, -0x1.33ada96417614p-34, 0x1.ddc4a629af677p-56, 0x1.379df6a52f424p-37, -0x1.35d870109f334p-38},
{-0x1.5629b3187b744p-11, 0x1.b8239c670e690p-11, -0x1.cb967b4446107p-12, -0x1.762676b30cfd6p-21, 0x1.5d1157082916dp-13, -0x1.0c16fcea7ddb2p-13, 0x1.84637d3f583cdp-15, 0x1.3937992ec9b02p-28, -0x1.6384af9ac219dp-17, 0x1.c738f198ab550p-18, -0x1.1adec9530a7adp-19, -0x1.2ed3c124b7492p-36, 0x1.952f970ac9b03p-22, -0x1.d599e3b2187a2p-23, 0x1.0b282393d4893p-24, 0x1.7c54ec550bd4bp-51, -0x1.4985ee872fc56p-27, 0x1.663fd6d84752ep-28, -0x1.80990f0dfb26ap-30, 0x1.36412c0552a81p-51, 0x1.ac79309fc7363p-33, -0x1.bd671f048b194p-34, 0x1.cac1ee5de78aap-36, -0x1.779b4a6572e09p-58},
};
// clang-format on

// Temme's uniform asymptotic expansion (1979; DLMF 8.12) for a >= 100 and
// |x / a - 1| <= 1/2: with a eta^2 / 2 = a (x/a - 1 - log(x/a)), eta of the sign of x - a,
//   Q = erfc(eta sqrt(a/2)) / 2 + R,  P = erfc(-eta sqrt(a/2)) / 2 - R,
//   R = e^(-a eta^2 / 2) / sqrt(2 pi a) sum_{k <= 8} c_k(eta) a^-k.
// The omitted terms are below 1e-19 relative there (|eta| <= 0.62). The tail on the side
// of x is formed directly (erfc of a positive argument, R a small correction of the
// same sign or a tenth of it), the other as 1 minus it. O(1) for any a (review NM-4:
// the series needed 9 sqrt(a) terms and gave up at a = 1e10).
constexpr double gamma_temme(double a, double x, bool upper) noexcept {
  const double t = (x - a) / a;               // x - a is exact here (Sterbenz)
  const double half_eta2 = -log1pmx_small(t); // eta^2 / 2
  const double eta = t < 0 ? -sqrt(2.0 * half_eta2) : sqrt(2.0 * half_eta2);
  const double inv_a = 1.0 / a;
  double s = 0.0;
  for (int k = temme_terms - 1; k >= 0; --k) {
    double c = 0.0;
    for (int n = temme_degree - 1; n >= 0; --n)
      c = c * eta + temme_coefficients[k][n];
    s = s * inv_a + c;
  }
  const double y = a * half_eta2;
  const double r = exp(-y) / sqrt(2.0 * pi * a) * s;
  const double tail = 0.5 * gamma_q(0.5, y); // erfc(sqrt y) / 2
  if (t >= 0) {
    const double q = tail + r;
    return upper ? q : 1.0 - q;
  }
  const double p = tail - r;
  return upper ? 1.0 - p : p;
}
} // namespace detail

// Regularized lower incomplete gamma P(a, x), a > 0, x >= 0.
constexpr double gamma_p(double a, double x) noexcept {
  if (isnan(a) || isnan(x) || a <= 0 || x < 0)
    return nan;
  if (x == 0)
    return 0.0;
  if (x == inf)
    return 1.0;
  if (a >= 100.0 && fabs(x - a) <= 0.5 * a)
    return detail::gamma_temme(a, x, false);
  return x < a + 1.0 ? detail::gamma_p_series(a, x) : 1.0 - detail::gamma_q_fraction(a, x);
}
// Regularized upper incomplete gamma Q(a, x) = 1 - P(a, x).
constexpr double gamma_q(double a, double x) noexcept {
  if (isnan(a) || isnan(x) || a <= 0 || x < 0)
    return nan;
  if (x == 0)
    return 1.0;
  if (x == inf)
    return 0.0;
  if (a >= 100.0 && fabs(x - a) <= 0.5 * a)
    return detail::gamma_temme(a, x, true);
  if (x >= a + 1.0)
    return detail::gamma_q_fraction(a, x);
  return a < 1.0 ? detail::gamma_q_small_a(a, x) : 1.0 - detail::gamma_p_series(a, x);
}

constexpr double chi2_cdf(double x, double nu) noexcept {
  return x <= 0 ? (isnan(x) || nu <= 0 ? nan : 0.0) : gamma_p(nu / 2, x / 2);
}
constexpr double chi2_sf(double x, double nu) noexcept {
  return x <= 0 ? (isnan(x) || nu <= 0 ? nan : 1.0) : gamma_q(nu / 2, x / 2);
}

// Standard normal CDF, through P(1/2, z^2/2) (erf(t) = P(1/2, t^2)).
constexpr double normal_cdf(double z) noexcept {
  if (isnan(z))
    return z;
  const double h = 0.5 * gamma_q(0.5, 0.5 * z * z); // the tail beyond |z|
  return z < 0 ? h : 1.0 - h;
}

constexpr double normal_quantile(double p) noexcept {
  if (isnan(p) || p < 0 || p > 1)
    return nan;
  if (p == 0)
    return -inf;
  if (p == 1)
    return inf;
  // Acklam's rational approximation (relative error 1.15e-9), then Halley steps on
  // the tail probability, which converge to full precision.
  constexpr double a[] = {-3.969683028665376e+01, 2.209460984245205e+02,  -2.759285104469687e+02,
                          1.383577518672690e+02,  -3.066479806614716e+01, 2.506628277459239e+00};
  constexpr double b[] = {-5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02,
                          6.680131188771972e+01, -1.328068155288572e+01};
  constexpr double c[] = {-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00,
                          -2.549732539343734e+00, 4.374664141464968e+00,  2.938163982698783e+00};
  constexpr double d[] = {7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00,
                          3.754408661907416e+00};
  const double q = p < 0.5 ? p : 1.0 - p; // the smaller tail
  double z;
  if (q < 0.02425) {
    const double t = sqrt(-2.0 * log(q));
    z = (((((c[0] * t + c[1]) * t + c[2]) * t + c[3]) * t + c[4]) * t + c[5]) /
        ((((d[0] * t + d[1]) * t + d[2]) * t + d[3]) * t + 1.0);
  } else {
    const double u = q - 0.5;
    const double r = u * u;
    z = (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * u /
        (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1.0);
  }
  z = -fabs(z); // the quantile of the lower tail q <= 1/2 is not positive
  // Refine on the tail probability itself, so tiny q keeps its relative accuracy.
  for (int i = 0; i < 4; ++i) {
    const double e = 0.5 * gamma_q(0.5, 0.5 * z * z) - q; // Phi(z) - q for z < 0
    const double pdf = exp(-0.5 * z * z) / 2.50662827463100050242;
    if (pdf == 0)
      break;
    const double step = e / pdf;
    z = z - step / (1.0 + 0.5 * z * step); // Halley
  }
  return p < 0.5 ? z : -z;
}

// The x with chi2_cdf(x, nu) = p. Solves on the smaller tail so upper quantiles keep
// their relative accuracy; Wilson-Hilferty start, safeguarded Halley iterations.
constexpr double chi2_quantile(double p, double nu) noexcept {
  if (isnan(p) || isnan(nu) || p < 0 || p > 1 || nu <= 0)
    return nan;
  if (p == 0)
    return 0.0;
  if (p == 1)
    return inf;
  const bool upper = p > 0.5;
  const double target = upper ? 1.0 - p : p;
  // A quantile below the smallest positive double (tiny nu, small p) is 0.
  constexpr double smallest = 0x1p-1073; // twice the least subnormal: x / 2 stays nonzero
  if (upper ? chi2_sf(smallest, nu) <= target : chi2_cdf(smallest, nu) >= target)
    return 0.0;
  const double z = normal_quantile(p);
  const double v = 2.0 / (9.0 * nu);
  double x = 1.0 - v + z * sqrt(v);
  x = x > 0 ? nu * x * x * x : 0.0;
  if (!(x > 0)) // far lower tail or tiny nu: P(x) ~ (x/2)^(nu/2) / Gamma(nu/2 + 1)
    x = 2.0 * exp((log(target) + lgamma(nu / 2 + 1)) / (nu / 2));
  if (!(x >= smallest))
    x = smallest;
  // Iterate on u = log x: the distribution spans hundreds of decades for small nu, and in
  // u the derivative is x pdf(x) = gamma_prefix(a, x/2) with f''/f' = a - x/2.
  const double a = nu / 2;
  double lo = 0.0; // bracket in x
  double hi = inf;
  double last_du = inf;
  double u = log(x);
  for (int i = 0; i < 400; ++i) {
    x = exp(u);
    if (x == 0) // stepped below the double range: the bracket's floor
      x = smallest;
    const double f = upper ? target - chi2_sf(x, nu) : chi2_cdf(x, nu) - target;
    if (f == 0)
      return x;
    if (f > 0) // f increases with x in both forms
      hi = x;
    else
      lo = x;
    const double dfdu = detail::gamma_prefix(a, x / 2);
    // Halley's step, unless it would not halve the error (then bisect, as rtsafe does).
    bool bisect = !(dfdu > 0 && isfinite(dfdu)) || fabs(2 * f) > fabs(last_du * dfdu);
    double next = u;
    if (!bisect) {
      const double step = f / dfdu;
      const double denom = 1.0 - 0.5 * step * (a - x / 2);
      next = u - (denom > 0.5 ? step / denom : step);
      if (fabs(next - u) <= 4 * detail::eps)
        return exp(next); // converged (possibly onto a bracket end)
      const double xn = exp(next);
      bisect = !(xn > lo && xn < hi);
    }
    if (bisect) { // geometric bisection; doubling steps in u while open on one side
      if (hi == inf)
        next = u + (last_du == inf ? 1.0 : fabs(last_du) * 2 + 1.0);
      else if (lo == 0)
        next = u - (last_du == inf ? 1.0 : fabs(last_du) * 2 + 1.0);
      else
        next = 0.5 * (log(lo) + log(hi));
    }
    last_du = next - u;
    if (hi != inf && lo > 0 && hi - lo <= 4 * detail::eps * hi)
      return sqrt(lo * hi);
    u = next;
  }
  return exp(u);
}

// ---------------------------------------------------------------------------------------
// Powers, roots and circular functions (decision 0033).

constexpr bool signbit(double x) noexcept { return (std::bit_cast<std::uint64_t>(x) >> 63) != 0; }
constexpr double copysign(double x, double sign) noexcept {
  return std::bit_cast<double>((std::bit_cast<std::uint64_t>(x) & ~(std::uint64_t{1} << 63)) |
                               (std::bit_cast<std::uint64_t>(sign) & (std::uint64_t{1} << 63)));
}

namespace detail {

// pi/2 in four parts (152 bits); the first three have at most 33 bits, so n * part is
// exact for |n| < 2^20. Three parts (119 bits) were not enough: near a multiple of pi/2
// the remainder can be 2^-54 at n = 4e5, and the omitted bits cost 3 ulp there.
inline constexpr double pio2_1 = 0x1.921fb544p+0;
inline constexpr double pio2_2 = 0x1.0b4611a6p-34;
inline constexpr double pio2_3 = 0x1.3198a2ep-69;
inline constexpr double pio2_4 = 0x1.b839a252049c1p-104;
inline constexpr double pio2_hi = 0x1.921fb54442d18p+0;
inline constexpr double pio2_lo = 0x1.1a62633145c07p-54;
inline constexpr double pi_hi = 0x1.921fb54442d18p+1;
inline constexpr double pi_lo = 0x1.1a62633145c07p-53;

// The bits of 2/pi after the binary point, most significant first (1280 bits: enough for
// the largest double's reduction window). Generated with mpmath at 2000 bits; fmath_test
// recomputes them from Machin's formula with vtr::wide.
inline constexpr std::uint64_t two_over_pi[20] = {
    0xa2f9836e4e441529ull, 0xfc2757d1f534ddc0ull, 0xdb6295993c439041ull, 0xfe5163abdebbc561ull,
    0xb7246e3a424dd2e0ull, 0x06492eea09d1921cull, 0xfe1deb1cb129a73eull, 0xe88235f52ebb4484ull,
    0xe99c7026b45f7e41ull, 0x3991d639835339f4ull, 0x9c845f8bbdf9283bull, 0x1ff897ffde05980full,
    0xef2f118b5a0a6d1full, 0x6d367ecf27cb09b7ull, 0x4f463f669e5fea2dull, 0x7527bac7ebe5f17bull,
    0x3d0739f78a5292eaull, 0x6bfb5fb11f8d5d08ull, 0x56033046fc7b6babull, 0xf0cfbc209af4361dull,
};

// Bits s .. s + 191 of 2/pi (bit 1 is the first after the point), as a 192-bit integer.
constexpr wide::UInt<256> two_over_pi_window(int s) noexcept {
  const int q = (s - 1) / 64;
  const int off = (s - 1) % 64;
  wide::UInt<320> u;
  for (int j = 0; j < 5; ++j)
    u = u | (wide::UInt<320>(two_over_pi[q + j]) << static_cast<std::size_t>(64 * (4 - j)));
  const wide::UInt<320> w = u >> static_cast<std::size_t>(128 - off);
  const wide::UInt<320> mask = (wide::UInt<320>(1u) << 192) - wide::UInt<320>(1u);
  return wide::UInt<256>(w & mask);
}

// x - n pi/2 as a double-double with |r| <= pi/4 (slightly more after rounding of n);
// returns n mod 4. Finite x only.
constexpr int reduce_pio2(double x, dd& r) noexcept {
  const double ax = fabs(x);
  if (ax <= 0x1.921fb54442d18p-1) {
    r = {x, 0.0};
    return 0;
  }
  if (ax < 0x1.921fb54442d18p+19) {            // Cody-Waite: n < 2^19, each n * part exact
    const double t = x * 0x1.45f306dc9c883p-1; // 2/pi
    const double n = static_cast<double>(static_cast<std::int64_t>(t < 0 ? t - 0.5 : t + 0.5));
    const double a = x - n * pio2_1;      // exact: both are multiples of ulp(x) or 2^-32
    const dd s = two_sum(a, -n * pio2_2); // n * pio2_2 and n * pio2_3 are exact
    const dd u = two_sum(s.hi, -n * pio2_3);
    const dd p = two_prod(n, pio2_4);
    const dd v = two_sum(u.hi, -p.hi);
    r = fast_two_sum(v.hi, v.lo + ((u.lo + s.lo) - p.lo));
    return static_cast<int>(static_cast<std::uint64_t>(static_cast<std::int64_t>(n)) & 3);
  }
  // Payne-Hanek: x = m 2^e; m 2^e (2/pi) mod 4 from the 192 bits of 2/pi that matter.
  std::uint64_t m = 0;
  int e = 0;
  decompose(ax, m, e);
  const int s = e - 1 > 1 ? e - 1 : 1; // bits before s contribute multiples of 4
  const int sh = s + 191 - e;          // fraction bits in the product
  const wide::UInt<256> prod = wide::UInt<256>(m) * two_over_pi_window(s);
  std::uint64_t n = (prod >> static_cast<std::size_t>(sh)).low64();
  const wide::UInt<256> frac =
      prod - ((prod >> static_cast<std::size_t>(sh)) << static_cast<std::size_t>(sh));
  const wide::UInt<256> top = frac >> static_cast<std::size_t>(sh - 128); // 128 bits
  std::uint64_t a1 = (top >> 64).low64();
  std::uint64_t a0 = top.low64();
  bool neg = false;
  if (a1 >> 63) { // fraction >= 1/2: round n up, the remainder is negative
    ++n;
    neg = true;
    a0 = ~a0 + 1;
    a1 = ~a1 + (a0 == 0 ? 1 : 0);
  }
  if (a1 == 0 && a0 == 0) {
    r = {0.0, 0.0};
  } else {
    const int lz = a1 ? std::countl_zero(a1) : 64 + std::countl_zero(a0);
    std::uint64_t b1 = 0, b0 = 0;
    if (lz >= 64) {
      b1 = a0 << (lz - 64);
    } else if (lz > 0) {
      b1 = (a1 << lz) | (a0 >> (64 - lz));
      b0 = a0 << lz;
    } else {
      b1 = a1;
      b0 = a0;
    }
    const double fh = ldexp(static_cast<double>(b1 >> 11), -53 - lz);
    const double fl = ldexp(static_cast<double>(((b1 & 0x7ff) << 42) | (b0 >> 22)), -106 - lz);
    const dd p = two_prod(fh, pio2_hi);
    r = fast_two_sum(p.hi, p.lo + (fh * pio2_lo + fl * pio2_hi));
  }
  if (neg)
    r = {-r.hi, -r.lo};
  if (x < 0) {
    r = {-r.hi, -r.lo};
    n = ~n + 1;
  }
  return static_cast<int>(n & 3);
}

// sin and cos of r = hi + lo, |r| <= pi/4 + a little: Taylor series to r^23 and r^24
// (truncation below 1e-24 relative), the leading terms kept apart from the rounded tail.
// Series coefficients, computed once at compile time (a table in .rodata, no divisions at
// run time).
struct coefficients30 {
  double c[30];
};
inline constexpr coefficients11 sin_coefficients = [] { // (-1)^n / (2n + 1)!, n = 1 .. 11
  coefficients11 t{};
  double f = 1.0;
  for (int k = 2; k <= 23; ++k) {
    f /= k;
    if (k & 1)
      t.c[(k - 3) / 2] = ((k - 1) / 2) & 1 ? -f : f;
  }
  return t;
}();
inline constexpr coefficients11 cos_coefficients = [] { // (-1)^n / (2n)!, n = 2 .. 12
  coefficients11 t{};
  double f = 1.0;
  for (int k = 2; k <= 24; ++k) {
    f /= k;
    if ((k & 1) == 0 && k >= 4)
      t.c[(k - 4) / 2] = (k / 2) & 1 ? -f : f;
  }
  return t;
}();
inline constexpr coefficients30 atan_coefficients = [] { // (-1)^n / (2n + 1), n = 1 .. 30
  coefficients30 t{};
  for (int n = 1; n <= 30; ++n)
    t.c[n - 1] = ((n & 1) ? -1.0 : 1.0) / (2 * n + 1);
  return t;
}();
constexpr double sin_kernel(dd r) noexcept {
  const double z = r.hi * r.hi;
  double p = 0.0;
  for (int i = 10; i >= 0; --i)
    p = p * z + sin_coefficients.c[i];
  return r.hi + (r.hi * z * p + r.lo * (1.0 - 0.5 * z));
}
constexpr double cos_kernel(dd r) noexcept {
  const dd z = two_prod(r.hi, r.hi);
  double p = 0.0;
  for (int i = 10; i >= 0; --i)
    p = p * z.hi + cos_coefficients.c[i];
  const double hz = 0.5 * z.hi;
  const double w = 1.0 - hz;
  return w + (((1.0 - w) - hz) + (z.hi * z.hi * p - 0.5 * z.lo - r.hi * r.lo));
}

// atan(u) for |u| <= 7/16: u + u^3 A(u^2), 30 terms (u^2 <= 0.192: truncation below 1e-22).
constexpr double atan_series_tail(double u) noexcept { // u^3 A(u^2)
  const double z = u * u;
  double p = 0.0;
  for (int n = 30; n >= 1; --n)
    p = p * z + atan_coefficients.c[n - 1];
  return u * z * p;
}

constexpr bool is_integer(double y) noexcept {
  return fabs(y) >= 0x1p52 || static_cast<double>(static_cast<std::int64_t>(y)) == y;
}
constexpr bool is_odd_integer(double y) noexcept {
  return fabs(y) < 0x1p53 && is_integer(y) && (static_cast<std::int64_t>(y) & 1) != 0;
}

} // namespace detail

constexpr double sin(double x) noexcept {
  if (!isfinite(x))
    return nan;
  if (fabs(x) < 0x1p-27)
    return x; // x^3/6 is below half an ulp of x
  detail::dd r{};
  switch (detail::reduce_pio2(x, r)) {
  case 0:
    return detail::sin_kernel(r);
  case 1:
    return detail::cos_kernel(r);
  case 2:
    return -detail::sin_kernel(r);
  default:
    return -detail::cos_kernel(r);
  }
}

constexpr double cos(double x) noexcept {
  if (!isfinite(x))
    return nan;
  if (fabs(x) < 0x1p-27)
    return 1.0;
  detail::dd r{};
  switch (detail::reduce_pio2(x, r)) {
  case 0:
    return detail::cos_kernel(r);
  case 1:
    return -detail::sin_kernel(r);
  case 2:
    return -detail::cos_kernel(r);
  default:
    return detail::sin_kernel(r);
  }
}

constexpr double atan(double x) noexcept {
  if (isnan(x))
    return x;
  const double t = fabs(x);
  if (t < 0x1p-27)
    return x;
  double base_hi = 0, base_lo = 0, u = 0;
  if (t < 0.4375) {
    u = t;
  } else if (t < 0.6875) { // atan(1/2) + atan((2t - 1) / (2 + t))
    base_hi = 0x1.dac670561bb4fp-2;
    base_lo = 0x1.a2b7f222f65e2p-56;
    u = (2.0 * t - 1.0) / (2.0 + t);
  } else if (t < 1.1875) { // pi/4 + atan((t - 1) / (t + 1))
    base_hi = 0.5 * detail::pio2_hi;
    base_lo = 0.5 * detail::pio2_lo;
    u = (t - 1.0) / (t + 1.0);
  } else if (t < 2.4375) { // atan(3/2) + atan((t - 3/2) / (1 + 3t/2))
    base_hi = 0x1.f730bd281f69bp-1;
    base_lo = 0x1.007887af0cbbdp-56;
    u = (t - 1.5) / (1.0 + 1.5 * t);
  } else { // pi/2 - atan(1/t)
    base_hi = detail::pio2_hi;
    base_lo = detail::pio2_lo;
    u = t == inf ? -0.0 : -1.0 / t;
  }
  const double a = base_hi + (u + (detail::atan_series_tail(u) + base_lo));
  return copysign(a, x);
}

constexpr double atan2(double y, double x) noexcept {
  if (isnan(x) || isnan(y))
    return nan;
  const double qpi = 0.5 * detail::pio2_hi; // pi/4
  if (isinf(x)) {
    if (isinf(y))
      return copysign(x > 0 ? qpi : 3.0 * qpi, y);
    return copysign(x > 0 ? 0.0 : detail::pi_hi, y);
  }
  if (isinf(y) || (x == 0 && y != 0))
    return copysign(detail::pio2_hi, y);
  if (y == 0)
    return signbit(x) ? copysign(detail::pi_hi, y) : y;
  const double t = fabs(y) / fabs(x); // overflow gives pi/2, underflow the tiny quotient
  double a = atan(t);
  if (x < 0)
    a = detail::pi_hi - (a - detail::pi_lo);
  return copysign(a, y);
}

constexpr double hypot(double x, double y) noexcept {
  if (isinf(x) || isinf(y))
    return inf;
  if (isnan(x) || isnan(y))
    return nan;
  double a = fabs(x), b = fabs(y);
  if (a < b) {
    const double t = a;
    a = b;
    b = t;
  }
  if (b == 0)
    return a;
  if (a > b * 0x1p60)
    return a; // sqrt(1 + (b/a)^2) rounds to 1
  // Scale a into [1, 2) so the squares neither overflow nor lose bits to underflow.
  std::uint64_t m = 0;
  int e = 0;
  detail::decompose(a, m, e);
  const int k = e + 52;
  a = detail::ldexp(a, -k);
  b = detail::ldexp(b, -k);
  const detail::dd a2 = detail::two_prod(a, a);
  const detail::dd b2 = detail::two_prod(b, b);
  const detail::dd s0 = detail::two_sum(a2.hi, b2.hi);
  const detail::dd s = detail::fast_two_sum(s0.hi, s0.lo + a2.lo + b2.lo);
  double h = sqrt(s.hi);
  const detail::dd h2 = detail::two_prod(h, h);
  h += (((s.hi - h2.hi) - h2.lo) + s.lo) / (2.0 * h);
  return detail::ldexp(h, k);
}

constexpr double cbrt(double x) noexcept {
  if (isnan(x) || isinf(x) || x == 0)
    return x;
  std::uint64_t m = 0;
  int e = 0;
  detail::decompose(fabs(x), m, e);
  // |x| = a 2^(3k), a in [1, 8).
  const int big_e = e + 52;
  const int k = big_e >= 0 ? big_e / 3 : -((-big_e + 2) / 3);
  const double a = detail::ldexp(
      std::bit_cast<double>((std::uint64_t{1023} << 52) | (m & detail::frac_mask)), big_e - 3 * k);
  double y = 0.857142857142857 + 0.142857142857143 * a; // within 12% on [1, 8)
  for (int i = 0; i < 6; ++i)                           // Newton: 0.12 -> 1e-17
    y -= (y * y * y - a) / (3.0 * y * y);
  // One more step on the residual y^3 - a computed in double-double.
  const detail::dd y2 = detail::two_prod(y, y);
  const detail::dd y3 = detail::two_prod(y2.hi, y);
  y -= (((y3.hi - a) + y3.lo) + y2.lo * y) / (3.0 * y * y);
  return copysign(detail::ldexp(y, k), x);
}

constexpr double pow(double x, double y) noexcept {
  if (y == 0 || x == 1)
    return 1.0;
  if (isnan(x) || isnan(y))
    return nan;
  if (y == 1)
    return x; // exact, even at the top of the range
  if (isinf(y)) {
    const double ax = fabs(x);
    if (ax == 1)
      return 1.0;
    return (ax < 1) == (y < 0) ? inf : 0.0;
  }
  const bool odd = detail::is_odd_integer(y);
  if (x == 0 || isinf(x)) {
    const bool small = x == 0; // 0^y or inf^y
    const double mag = (small == (y < 0)) ? inf : 0.0;
    return odd ? copysign(mag, x) : mag;
  }
  double sign = 1.0;
  if (x < 0) {
    if (!detail::is_integer(y))
      return nan;
    if (odd)
      sign = -1.0;
    x = -x;
    if (x == 1)
      return sign; // (-1)^y, y an integer of any size
  }
  const detail::dd l = detail::log_dd(x);
  // |log x| >= 2^-53 for x != 1, so |y| >= 2^64 puts |y log x| past the exp range (and the
  // product split below needs |y| < 2^995).
  if (fabs(y) >= 0x1p64)
    return sign * (((y > 0) == (l.hi > 0)) ? inf : 0.0);
  const detail::dd p = detail::two_prod(y, l.hi);
  const detail::dd z = detail::fast_two_sum(p.hi, p.lo + y * l.lo);
  if (z.hi > 709.8)
    return sign * inf;
  if (z.hi < -745.2)
    return sign * 0.0;
  if (z.hi > 709) {
    // Near overflow exp(z.hi) may be inf while z.hi + z.lo is not past it (and inf times a
    // negative z.lo would make inf - inf): take exp(z - ln 2), then double it; the doubling
    // is exact or overflows as the true result does.
    const detail::dd w0 = detail::two_sum(z.hi, -detail::ln2_hi);
    const detail::dd w = detail::fast_two_sum(w0.hi, w0.lo + (z.lo - detail::ln2_lo));
    const double ew = exp(w.hi);
    return sign * (2.0 * (ew + ew * w.lo));
  }
  const double ez = exp(z.hi);
  return sign * (ez + ez * z.lo);
}

} // namespace vtr::fmath
