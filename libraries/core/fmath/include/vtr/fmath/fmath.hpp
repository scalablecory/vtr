// Freestanding double-precision math (decision 0032): what the estimators need from libm,
// for builds that have none.
//
//   sqrt         correctly rounded (round to nearest even), from an exact integer root
//   exp, log     within 1 ulp (tested against the host libm)
//   expm1, log1p accurate near zero
//   lgamma       x > 0; absolute error below 1e-14 (relative where |lgamma| > 1)
//   gamma_p/q    regularized incomplete gamma P(a, x), Q(a, x) = 1 - P, each computed
//                directly (no cancellation in the tail that is small)
//   normal_cdf, normal_quantile
//   chi2_cdf, chi2_quantile   the chi-squared distribution with nu > 0 degrees of freedom
//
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
  if (isnan(x))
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
} // namespace detail

constexpr double log(double x) noexcept {
  if (isnan(x) || x == inf)
    return x;
  if (x < 0)
    return nan;
  if (x == 0)
    return -inf;
  std::uint64_t m;
  int e;
  detail::decompose(x, m, e);
  // x = (m / 2^52) 2^(e + 52), mantissa in [1, 2); fold to [sqrt(1/2), sqrt(2)).
  double mant = std::bit_cast<double>((std::uint64_t{1023} << 52) | (m & detail::frac_mask));
  int k = e + 52;
  if (mant > 1.41421356237309504880) {
    mant *= 0.5;
    ++k;
  }
  const double l = detail::log1p_reduced(mant - 1.0);
  return k * detail::ln2_hi + (l + k * detail::ln2_lo);
}

constexpr double log1p(double x) noexcept {
  if (isnan(x))
    return x;
  if (x < -1)
    return nan;
  if (x == -1)
    return -inf;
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

namespace detail {
inline constexpr int max_iterations = 10000;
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

// x^a e^-x / Gamma(a) = (x/a)^a e^(a-x) sqrt(a / 2pi) e^-stirlerr(a). The exponent
// a (log(x/a) - (x/a - 1)) is formed without the cancellation of a log x - x - lgamma(a),
// which loses about |a log x| ulps when a is large.
constexpr double gamma_prefix(double a, double x) noexcept {
  const double t = (x - a) / a;
  const double e = fabs(t) <= 0.5 ? a * log1pmx_small(t) : a * log(x / a) - (x - a);
  return exp(e) * sqrt(a / (2.0 * pi)) * exp(-stirling_error(a));
}
// P(a, x) by its power series; converges fast for x < a + 1.
constexpr double gamma_p_series(double a, double x) noexcept {
  double term = 1.0 / a;
  double sum = term;
  for (int n = 1; n < max_iterations; ++n) {
    term *= x / (a + n);
    sum += term;
    if (fabs(term) < fabs(sum) * eps * 0.5)
      break;
  }
  return sum * gamma_prefix(a, x);
}
// Q(a, x) by Legendre's continued fraction (modified Lentz); for x >= a + 1.
constexpr double gamma_q_fraction(double a, double x) noexcept {
  constexpr double tiny = 1e-300;
  double b = x + 1.0 - a;
  double c = 1.0 / tiny;
  double d = 1.0 / b;
  double h = d;
  for (int n = 1; n < max_iterations; ++n) {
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
    if (fabs(delta - 1.0) < eps)
      break;
  }
  return gamma_prefix(a, x) * h;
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
  return x < a + 1.0 ? 1.0 - detail::gamma_p_series(a, x) : detail::gamma_q_fraction(a, x);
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

} // namespace vtr::fmath
