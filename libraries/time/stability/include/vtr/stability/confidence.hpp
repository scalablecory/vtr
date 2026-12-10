// How much to trust a stability estimate, and what produced it.
//
//   identify_noise(x, m)   the power-law noise type of a phase record at averaging factor
//                          m by the lag-1 autocorrelation method (Riley and Greenhall,
//                          "Power law noise identification using the lag 1
//                          autocorrelation", EFTF 2004): alpha = 2 white PM, 1 flicker
//                          PM, 0 white FM, -1 flicker FM, -2 random-walk FM (the
//                          frequency PSD exponent), and the unrounded estimate
//   edf_avar(N, m, alpha)  equivalent degrees of freedom of the overlapping Allan
//                          variance from N phase points at averaging factor m, by the
//                          empirical formulas of NIST SP 1065 (Riley 2008), section 5.3
//                          (after Howe, Allan and Barnes)
//   chi2_interval          the two-sided confidence interval of a variance with edf
//                          degrees of freedom: [edf s2 / chi2(1 - a/2), edf s2 / chi2(a/2)]
//   three_cornered_hat     the individual variances of three clocks from the variances of
//                          their three pairwise differences (Gray and Allan 1974); a
//                          negative result means the estimates are too noisy or the clocks
//                          correlated, and is reported, not clamped
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/fmath/fmath.hpp>

namespace vtr::stability {

struct noise_id {
  int alpha = 0;         // rounded frequency-noise exponent, -2 .. 2
  double estimate = 0.0; // unrounded
  bool ok = false;       // false: too few points (fewer than 32 after decimation)
};

// x: phase samples; m: averaging factor (the record is decimated by m first); scratch:
// caller-owned working space; at most scratch.size() decimated points are used (the
// first ones: a shorter record at the same m, never a coarser m).
inline noise_id identify_noise(std::span<const std::int64_t> x, std::size_t m,
                               std::span<double> scratch) noexcept {
  noise_id r;
  if (m == 0)
    return r;
  const std::size_t n = x.size() / m;
  if (n < 32 || scratch.size() < 32)
    return r;
  // Work in double on the decimated record, relative to its first sample.
  double* z = scratch.data();
  const std::size_t len = n < scratch.size() ? n : scratch.size();
  for (std::size_t i = 0; i < len; ++i)
    z[i] = static_cast<double>(x[i * m] - x[0]);
  std::size_t zl = len;
  // Phase data: d up to 2 for the Allan family (dmin 0, dmax 2); p is the phase PSD
  // exponent, alpha = p + 2.
  for (int d = 0;; ++d) {
    // Detrend (remove the mean) and take the lag-1 autocorrelation.
    double mean = 0;
    for (std::size_t i = 0; i < zl; ++i)
      mean += z[i];
    mean /= static_cast<double>(zl);
    double num = 0, den = 0;
    for (std::size_t i = 0; i < zl; ++i) {
      const double a = z[i] - mean;
      den += a * a;
      if (i + 1 < zl)
        num += a * (z[i + 1] - mean);
    }
    const double r1 = den > 0 ? num / den : 0.0;
    const double delta = r1 / (1 + r1);
    if (delta < 0.25 || d >= 2) {
      const double p = -2 * (delta + d);
      r.estimate = p + 2;
      const double a = r.estimate;
      r.alpha = static_cast<int>(a < 0 ? a - 0.5 : a + 0.5);
      r.alpha = r.alpha > 2 ? 2 : (r.alpha < -2 ? -2 : r.alpha);
      r.ok = true;
      return r;
    }
    for (std::size_t i = 0; i + 1 < zl; ++i)
      z[i] = z[i + 1] - z[i];
    --zl;
  }
}

// Equivalent degrees of freedom of the overlapping AVAR (N phase points, factor m).
constexpr double edf_avar(std::size_t n_points, std::size_t m, int alpha) noexcept {
  const double N = static_cast<double>(n_points);
  const double M = static_cast<double>(m);
  if (n_points < 2 * m + 1 || m == 0)
    return 0.0;
  switch (alpha) {
  case 2: // white PM
    return (N + 1) * (N - 2 * M) / (2 * (N - M));
  case 1: // flicker PM
    return fmath::exp(
        fmath::sqrt(fmath::log((N - 1) / (2 * M)) * fmath::log((2 * M + 1) * (N - 1) / 4)));
  case 0: // white FM
    return (3 * (N - 1) / (2 * M) - 2 * (N - 2) / N) * 4 * M * M / (4 * M * M + 5);
  case -1: // flicker FM
    return m == 1 ? 2 * (N - 2) * (N - 2) / (2.3 * N - 4.9) : 5 * N * N / (4 * M * (N + 3 * M));
  case -2: // random-walk FM
    return (N - 2) / M * ((N - 1) * (N - 1) - 3 * M * (N - 1) + 4 * M * M) / ((N - 3) * (N - 3));
  default:
    return 0.0;
  }
}

// The variances edf_greenhall covers: all fully overlapping, from phase data.
enum class variance_kind : std::uint8_t {
  avar, // Allan: second differences of phase (d = 2), unmodified
  mvar, // modified Allan (and TVAR, a multiple of it): d = 2, phase averaged over m
  hvar, // Hadamard: third differences (d = 3), unmodified
};

namespace detail {
// The generalized autocovariance of power-law phase noise (Greenhall and Riley 2003,
// "Uncertainty of stability variances based on finite differences", 35th PTTI, sw),
// up to a factor that cancels in the EDF.
constexpr double gr_sw(double t, int alpha) noexcept {
  const double a = t < 0 ? -t : t;
  switch (alpha) {
  case 2:
    return -a;
  case 1:
    return a == 0 ? 0.0 : t * t * fmath::log(a);
  case 0:
    return a * a * a;
  case -1:
    return a == 0 ? 0.0 : t * t * t * t * fmath::log(a);
  case -2:
    return a * a * a * a * a;
  case -3:
    return a == 0 ? 0.0 : t * t * t * t * t * t * fmath::log(a);
  case -4:
    return a * a * a * a * a * a * a;
  default:
    return 0.0;
  }
}
// The same after the averaging filter (t in units of tau = m tau0): the paper's continuous
// average over 1/F (F = m: one sample, F = 1: the modified variances' tau average), or,
// with f = 0, no filter at all (point-sampled phase, the F -> infinity limit, defined for
// alpha <= 0). With `discrete` = m > 0, the mean of m point samples instead (the modified
// variances' average as the estimator computes it; alpha <= 0).
constexpr double gr_sx(double t, double f, int alpha, std::size_t discrete = 0) noexcept {
  if (discrete != 0) {
    // GACV of the mean of m samples: triangle weights over the m - 1 lags each side.
    const auto m = static_cast<double>(discrete);
    double s = m * gr_sw(t, alpha + 2);
    for (std::size_t u = 1; u < discrete; ++u) {
      const double w = static_cast<double>(discrete - u), du = static_cast<double>(u) / m;
      s += w * (gr_sw(t - du, alpha + 2) + gr_sw(t + du, alpha + 2));
    }
    return s / (m * m);
  }
  if (f == 0)
    return gr_sw(t, alpha + 2);
  return f * f * (2 * gr_sw(t, alpha) - gr_sw(t - 1 / f, alpha) - gr_sw(t + 1 / f, alpha));
}
// And after the d-th difference (binomial weights of the difference's autocorrelation).
constexpr double gr_sz(double t, double f, int alpha, int d, std::size_t discrete = 0) noexcept {
  const auto sx = [&](double u) { return gr_sx(u, f, alpha, discrete); };
  switch (d) {
  case 1:
    return 2 * sx(t) - sx(t - 1) - sx(t + 1);
  case 2:
    return 6 * sx(t) - 4 * (sx(t - 1) + sx(t + 1)) + sx(t - 2) + sx(t + 2);
  case 3:
    return 20 * sx(t) - 15 * (sx(t - 1) + sx(t + 1)) + 6 * (sx(t - 2) + sx(t + 2)) -
           (sx(t - 3) + sx(t + 3));
  default:
    return 0.0;
  }
}
// Lags summed term by term; past it the sum is taken in graded blocks.
inline constexpr double gr_exact_lags = 4096;

// 1 / EDF: the sum over the J lags where the terms are correlated. Up to gr_exact_lags
// lags, every lag. Past it (m above about 1000) the summand, smooth in k / S away from
// whole multiples of S, is summed in blocks that grow with the distance from them: within
// 0.05% of the full sum (tested at m = 1500 to 20000), in O(log m) evaluations instead of
// O(m) (review M3T-13: 9 s at m = 1e6). Greenhall and Riley's own shortcut for large J
// is a table-driven approximation of the same sum.
constexpr double gr_inverse_edf(double j, double big_m, double s, double f, int alpha, int d,
                                std::size_t discrete = 0,
                                double exact_lags = gr_exact_lags) noexcept {
  const double z0 = gr_sz(0, f, alpha, d, discrete);
  if (!(z0 != 0))
    return 0.0;
  auto term = [&](double k) {
    const double z = gr_sz(k / s, f, alpha, d, discrete);
    return 2 * (1 - k / big_m) * z * z;
  };
  double sum = z0 * z0;
  const double zj = gr_sz(j / s, f, alpha, d, discrete);
  sum += (1 - j / big_m) * zj * zj;
  if (j <= exact_lags) {
    for (double k = 1; k < j; ++k)
      sum += term(k);
  } else {
    // Blocks of lags, each summed as its length times the summand at its midpoint. A
    // block is at most 1/32 of its distance from the nearest multiple of S (where the
    // summand has its kinks, and for white and flicker PM its spikes a lag wide), so
    // lags near one are summed one by one and the block error, (len / dist)^2 / 24
    // relative, stays below 4e-5; about 32 ln S blocks on each side of each multiple.
    const auto lags = static_cast<std::uint64_t>(j), per = static_cast<std::uint64_t>(s);
    std::uint64_t k = 1;
    while (k < lags) {
      const std::uint64_t r = k % per, dist = r < per - r ? r : per - r;
      std::uint64_t len = dist / 32 > 1 ? dist / 32 : 1;
      if (len > lags - k)
        len = lags - k;
      sum += len == 1 ? term(static_cast<double>(k))
                      : static_cast<double>(len) *
                            term(static_cast<double>(k) + static_cast<double>(len - 1) / 2);
      k += len;
    }
  }
  return sum / (z0 * z0 * big_m);
}
} // namespace detail

// Equivalent degrees of freedom of a fully overlapping AVAR, MVAR (TVAR) or HVAR from
// N phase points at averaging factor m, for power-law noise of frequency exponent alpha
// (2 to -4), by the general algorithm of Greenhall and Riley 2003 (NIST SP 1065 5.3 cites
// it as the exact method). 0 when the record is too short (fewer than L = m/F + d m
// points), for an alpha the variance does not converge at (alpha + 2d <= 1), or for
// white PM with fewer terms than the closed form needs.
constexpr double edf_greenhall(variance_kind k, std::size_t n_points, std::size_t m,
                               int alpha) noexcept {
  if (m == 0 || alpha > 2 || alpha < -4)
    return 0.0;
  const int d = k == variance_kind::hvar ? 3 : 2;
  if (alpha + 2 * d <= 1)
    return 0.0;
  const bool modified = k == variance_kind::mvar;
  const auto ud = static_cast<std::size_t>(d);
  // Points one term spans, L = m / F + d m (F = m unmodified, 1 modified); with every
  // sample starting a term (stride 1, S = m) there are M = N - L + 1 terms, and terms
  // within J = (d + 1) S samples of each other are correlated.
  if (m > (~std::size_t{0} - 1) / (ud + 1))
    return 0.0;
  const std::size_t l = (modified ? m : 1) + ud * m;
  if (n_points < l)
    return 0.0;
  const std::size_t terms = n_points - l + 1;
  const std::size_t lags = terms < (ud + 1) * m ? terms : (ud + 1) * m;
  const double mm = static_cast<double>(m), s = mm;
  const double big_m = static_cast<double>(terms), j = static_cast<double>(lags);
  double inv = 0.0;
  // The data are point samples of phase. The paper models the unmodified variances' phase
  // as averaged over one sample (F = m) and the modified variances' average as continuous
  // (F = 1); both differ from point samples at small m, by 17% for white FM at m = 1
  // (exact: 2 (N - 2) / 3). So for alpha <= 0 the unmodified case takes the unfiltered
  // phase (F -> infinity, exact), and the modified case the discrete m-sample mean while
  // m (d + 1) <= 100 (the paper's own switch; past it the continuous average is within a
  // percent and the discrete sum costs m^2). For alpha >= 1 the continuous models are
  // exact for white PM (its m-sample mean has the same triangle covariance) and the
  // convention for flicker PM, whose point samples need a bandwidth.
  if (modified) {
    const std::size_t disc = alpha <= 0 && mm * (d + 1) <= 100 ? m : 0;
    inv = detail::gr_inverse_edf(j, big_m, s, 1.0, alpha, d, disc);
  } else if (alpha <= 0) {
    inv = detail::gr_inverse_edf(j, big_m, s, 0.0, alpha, d);
  } else if (alpha == 1) {
    inv = detail::gr_inverse_edf(j, big_m, s, mm, alpha, d);
  } else if (terms <= ud * m) {
    // White PM, unmodified, on a short record: the closed form needs ceil(M / S) > d, the
    // general sum (exact for white PM with F = m) does not (review NM-13).
    inv = detail::gr_inverse_edf(j, big_m, s, mm, alpha, d);
  } else { // white PM, unmodified: closed form
    // a0 = C(4d, 2d) / C(2d, d)^2, a1 = d / 2.
    const double a0 = d == 2 ? 70.0 / 36.0 : 924.0 / 400.0;
    inv = (a0 - (d / 2.0) / (big_m / s)) / big_m;
  }
  return inv > 0 ? 1 / inv : 0.0;
}

struct interval {
  double low = 0.0, high = 0.0;
};

// The 1 - alpha_level confidence interval of a variance estimate s2 with edf degrees of
// freedom (take square roots for a deviation).
constexpr interval chi2_interval(double s2, double edf, double alpha_level = 0.317) noexcept {
  if (!(edf > 0))
    return {0.0, fmath::inf};
  return {edf * s2 / fmath::chi2_quantile(1 - alpha_level / 2, edf),
          edf * s2 / fmath::chi2_quantile(alpha_level / 2, edf)};
}

struct hat {
  double a = 0.0, b = 0.0, c = 0.0;
};

// Individual variances from the pairwise variances var(a - b), var(a - c), var(b - c).
constexpr hat three_cornered_hat(double ab, double ac, double bc) noexcept {
  return {(ab + ac - bc) / 2, (ab + bc - ac) / 2, (ac + bc - ab) / 2};
}

} // namespace vtr::stability
