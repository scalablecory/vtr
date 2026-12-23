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
//   edf_greenhall          the exact EDF of overlapping AVAR, MVAR and HVAR (Greenhall and
//                          Riley 2003)
//   edf_totvar, edf_mtotvar, edf_htotvar, edf_theo1
//                          EDF of the Total and Theo estimators, made from their exact
//                          values (decision 0057)
//   chi2_interval          the two-sided confidence interval of a variance with edf
//                          degrees of freedom: [edf s2 / chi2(1 - a/2), edf s2 / chi2(a/2)]
//   three_cornered_hat     the individual variances of three clocks from the variances of
//                          their three pairwise differences (Gray and Allan 1974); a
//                          negative result means the estimates are too noisy or the clocks
//                          correlated, and is reported, not clamped
//   n_cornered_hat         the same for M clocks (at least three marked) by least squares
//                          over every pair
#pragma once

#include <array>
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

// Equivalent degrees of freedom of the overlapping AVAR (N phase points, factor m); 0: too few.
constexpr double edf_avar(std::size_t n_points, std::size_t m, int alpha) noexcept {
  const double N = static_cast<double>(n_points);
  const double M = static_cast<double>(m);
  if (n_points < 2 * m + 1 || m == 0 || (alpha == -2 && n_points < 4))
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
  case -2: // random-walk FM; a pole at N = 3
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

// EDF of the Total and Theo estimators (decision 0057). The exact EDF of each, for the
// discrete power-law noise the tests simulate, is a ratio of traces of its quadratic form
// (tests/edf_reference.py); it costs O(N^3), so these ship fits and a table made from it,
// with the worst error measured on cells off the grids they were made on
// (`total_edf_test`). NIST SP 1065's empirical TOT forms agree with the exact values for
// large m; its MTOT and Theo1 forms, as recalled, do not (up to tens of percent), so
// none is used as such. alpha is the frequency exponent; 0 where not covered.

namespace detail {
// q . (v, 1, 1 / w, 1 / w^2): the per-m form of m = 1 .. 7.
constexpr double total_small(const double* q, double v, double w) noexcept {
  return q[0] * v + q[1] + (q[2] + q[3] / w) / w;
}
} // namespace detail

// TOTVAR, alpha 0, -1, -2 (TOTVAR is not for PM noise), 1 <= m <= N / 2. With r = N / m,
// for m >= 8
//   edf = (p0 r - p1 + p2 / r + (p5 r + p6) / m) m^2 / (m^2 + p3 m + p4),
// within 1.1% of the exact EDF (white FM 0.04%: 3 (N - 1) / (2m) 4m^2 / (4m^2 + 5), SP
// 1065's 1.5 T / tau with AVAR's small-m factor); each m below 8 has its own
// q . (r, 1, 1/r, 1/r^2), within 0.35% (random-walk FM at m = 1: exactly N - 2, its
// second differences being independent).
constexpr double edf_totvar(std::size_t n_points, std::size_t m, int alpha) noexcept {
  if (m == 0 || n_points < 3 || m > n_points / 2 || alpha > 0 || alpha < -2)
    return 0.0;
  const double mm = static_cast<double>(m), r = static_cast<double>(n_points) / mm;
  if (m < 8) {
    constexpr double q[3][7][4] = {
        {{0.66611553, -1.0570097, -0.60964025, 2.3541685},
         {1.1442552, -0.66288807, 0.81380377, -1.7277918},
         {1.3180736, -0.73450848, 0.37915638, -0.75233461},
         {1.3916055, -0.36788445, 0.18103, -0.38823771},
         {1.4288527, -0.40649284, 0.10902141, -0.22003106},
         {1.4498385, -0.24972342, 0.067149877, -0.1385702},
         {1.4627978, -0.27205278, 0.0433665, -0.088248912}},
        {{0.81053497, -1.4748174, 0.037666827, 0.27579931},
         {1.1877492, -0.96724787, 1.3726912, -2.6622839},
         {1.2167062, -0.87900313, 1.3208525, -2.3344575},
         {1.2094204, -0.66699938, 1.1814398, -1.9566642},
         {1.2025625, -0.64454007, 1.1765348, -1.8330413},
         {1.1962442, -0.58353619, 1.1293941, -1.6786808},
         {1.1914655, -0.56231317, 1.0803168, -1.5603885}},
        {{1, -2, 0, 0},
         {1.0281832, -0.91966269, -0.17905725, 0.68889441},
         {0.97782628, -0.74376704, -0.13400292, 0.59492341},
         {0.95674365, -0.64537682, -0.088791523, 0.53279867},
         {0.94618246, -0.59726449, -0.078860553, 0.49234854},
         {0.94039796, -0.56413991, -0.064771137, 0.46144792},
         {0.93686819, -0.54306519, -0.054624284, 0.43614933}},
    };
    return detail::total_small(q[-alpha][m - 1], r, r);
  }
  constexpr double p[3][7] = {
      {1.4998484, -0.0025607134, -0.0053462555, -0.17457118, 1.1951583, -0.26479901, -1.49041},
      {1.1580223, 0.21311555, 0.07149572, 2.1846886, -0.18755455, 2.7712821, -2.1889895},
      {0.92958792, 0.46808922, 0.24107954, -0.67743486, -0.65159547, -0.65581713, -0.48533144},
  };
  const double* c = p[-alpha];
  return (c[0] * r - c[1] + c[2] / r + (c[5] * r + c[6]) / mm) * mm * mm /
         (mm * mm + c[3] * mm + c[4]);
}

// MTOTVAR and TTOTVAR (the same up to a constant), alpha 2 to -2, 3m <= N. With
// s = (N - 3m + 1) / m, the segments per m, and g(s) = (s, 1, 1 / (s + p3)), for m >= 8
//   edf = (p0, p1, p2) . g + (p4, p5, p6) . g / m + (p7, p8, p9) . g / m^2,
// within 4.3% of the exact EDF for white PM, 2.1% flicker PM, 0.9% for the FM noises;
// each m below 8 has its own q . (s, 1, 1/(s+1), 1/(s+1)^2), within 1.7% (random-walk FM
// at m = 1: exactly N - 2).
constexpr double edf_mtotvar(std::size_t n_points, std::size_t m, int alpha) noexcept {
  if (m == 0 || m > n_points / 3 || alpha > 2 || alpha < -2)
    return 0.0;
  const double mm = static_cast<double>(m);
  const double s = static_cast<double>(n_points - 3 * m + 1) / mm;
  if (m < 8) {
    constexpr double q[5][7][4] = {
        {{0.51394814, 0.29405628, -0.19326587, 1.1538557},
         {1.2389453, 0.50339696, 4.599438, -3.771784},
         {1.411038, 0.37356489, 6.1114205, -4.8396272},
         {1.6547796, 0.54889485, 6.8576718, -5.138908},
         {1.6669451, 0.40628969, 7.3095902, -5.3179465},
         {1.7691856, 0.42369327, 7.7515522, -5.5082109},
         {1.754123, 0.42157043, 7.6416763, -5.3258554}},
        {{0.57602527, 0.27975209, -0.22835926, 1.0329677},
         {1.2324874, 0.48759144, 3.7894607, -2.7506762},
         {1.2560482, 0.38594046, 4.3012258, -2.8407152},
         {1.3066284, 0.48815379, 4.1766736, -2.4932442},
         {1.2827787, 0.40089689, 4.3109427, -2.5015605},
         {1.2885775, 0.40540356, 4.2996323, -2.4149324},
         {1.2721591, 0.4046555, 4.2130969, -2.3088724}},
        {{0.66642228, 0.24250466, -0.13546653, 0.63490803},
         {1.2166426, 0.51404355, 2.8419807, -1.846826},
         {1.1618039, 0.48189963, 2.7743546, -1.4790035},
         {1.1517946, 0.54950609, 2.5043091, -1.1192311},
         {1.132229, 0.51422746, 2.5272398, -1.0895879},
         {1.1260155, 0.52112129, 2.4726815, -1.0132646},
         {1.1175465, 0.52489078, 2.4223573, -0.95794074}},
        {{0.8105662, 0.14312441, 0.081612938, 0.022009173},
         {1.173453, 0.5791936, 1.2398101, -0.28411523},
         {1.0830265, 0.6092967, 0.92972993, 0.16692718},
         {1.0605152, 0.62254791, 0.84837414, 0.27427087},
         {1.0446279, 0.62761322, 0.8029337, 0.31083885},
         {1.0385546, 0.62931699, 0.79211834, 0.3191696},
         {1.0335599, 0.6297971, 0.78386078, 0.32115626}},
        {{1, 0, 0, 0},
         {0.94364776, 0.4642345, -0.29928635, 1.5398093},
         {0.85884298, 0.40751339, 0.052081549, 1.1009602},
         {0.83693603, 0.38096766, 0.229376, 0.88017086},
         {0.82692675, 0.35233688, 0.36925801, 0.7222121},
         {0.82234363, 0.33829899, 0.44696616, 0.6331179},
         {0.81912531, 0.32804064, 0.50028302, 0.57146723}},
    };
    return detail::total_small(q[2 - alpha][m - 1], s, s + 1);
  }
  constexpr double p[5][10] = {
      {1.9215119, -2.3076749, 52.692736, 9.0523146, -0.83501728, 21.417784, -209.86434, 0.93615258,
       -100.31813, 886.59437},
      {1.2511275, -0.07150014, 8.2584021, 3.2589497, -0.074551961, 3.8988166, -14.025256, 2.2837079,
       -15.933144, 58.2254},
      {1.1057119, 0.41071752, 2.9934261, 1.8302561, -0.091163296, 1.1263702, -2.5518368, 1.3799971,
       -3.8324688, 8.8272318},
      {1.0228717, 0.61236859, 0.8495952, 0.78163855, 0.017663612, -0.2628939, 0.47392257,
       0.49212442, 1.0273725, -1.1382107},
      {0.81031201, 0.31430756, 0.72230603, 0.7221062, 0.028391981, -0.39894073, 0.68092107,
       0.39642884, 0.10672523, -0.2468559},
  };
  const double* c = p[2 - alpha];
  const double u = 1 / (s + c[3]);
  return c[0] * s + c[1] + c[2] * u + (c[4] * s + c[5] + c[6] * u) / mm +
         (c[7] * s + c[8] + c[9] * u) / (mm * mm);
}

// HTOTVAR, alpha 0 to -4, 3m <= N - 1: MTOT's construction on the N - 1 frequency values,
// whose noise is the phase's with alpha + 2, so exactly edf_mtotvar(N - 1, m, alpha + 2).
// At m = 1 HTOTVAR is HVAR, with its own q . (N, 1, 1/N, 1/N^2), within 0.6% (random-run
// FM: exactly N - 3, the third differences being independent). edf_greenhall's
// continuous model is 10 to 24% from the discrete noise there.
constexpr double edf_htotvar(std::size_t n_points, std::size_t m, int alpha) noexcept {
  if (m == 0 || n_points < 4 || alpha > 0 || alpha < -4)
    return 0.0;
  if (m == 1) {
    constexpr double q[5][4] = {
        {0.51293998, -1.1191186, -2.3722867, 10.541725},
        {0.57518524, -1.338818, -2.071656, 8.8759107},
        {0.66587459, -1.6869323, -1.3105534, 5.6069387},
        {0.81050064, -2.2742464, -0.045326717, 0.69665271},
        {1, -3, 0, 0},
    };
    const double n = static_cast<double>(n_points);
    return detail::total_small(q[-alpha], n, n);
  }
  return edf_mtotvar(n_points - 1, m, alpha + 2);
}

namespace detail {
// log(EDF / s) of Theo1 at m = 2^1 .. 2^9 (rows) and t = (N - m) / m = 2^-9 .. 2^3
// (columns), s = m for PM noise and 1 otherwise; [2 - alpha][row][column]. A node with
// t < 1/m (no such record) holds the value at t = 1/m. tests/edf_reference.py --theo1.
inline constexpr double theo1_log_edf[5][9][13] = {
    {// alpha 2
     {-0.693147, -0.693147, -0.693147, -0.693147, -0.693147, -0.693147, -0.693147, -0.693147,
      -0.693147, -0.367725, 0.165792, 0.787763, 1.447136},
     {-0.861770, -0.861770, -0.861770, -0.861770, -0.861770, -0.861770, -0.861770, -0.861770,
      -0.327687, 0.020619, 0.494798, 1.094158, 1.743516},
     {-1.297372, -1.297372, -1.297372, -1.297372, -1.297372, -1.297372, -1.297372, -0.763587,
      -0.246994, 0.159863, 0.593687, 1.178686, 1.821850},
     {-1.829963, -1.829963, -1.829963, -1.829963, -1.829963, -1.829963, -1.277742, -0.738220,
      -0.204283, 0.254084, 0.662816, 1.239271, 1.878811},
     {-2.409985, -2.409985, -2.409985, -2.409985, -2.409985, -1.842279, -1.286328, -0.733583,
      -0.179969, 0.316318, 0.709518, 1.280827, 1.918204},
     {-3.022867, -3.022867, -3.022867, -3.022867, -2.441241, -1.871006, -1.304589, -0.737172,
      -0.166587, 0.357304, 0.740621, 1.308710, 1.944743},
     {-3.659054, -3.659054, -3.659054, -3.065360, -2.482562, -1.903998, -1.325453, -0.744458,
      -0.159830, 0.384803, 0.761600, 1.327588, 1.962746},
     {-4.311362, -4.311362, -3.707425, -3.113808, -2.524583, -1.936016, -1.345995, -0.753231,
      -0.157032, 0.403770, 0.776103, 1.340662, 1.975227},
     {-4.974723, -4.362148, -3.759304, -3.160859, -2.563445, -1.965205, -1.365080, -0.762348,
      -0.156560, 0.417239, 0.786409, 1.349962, 1.984110}},
    {// alpha 1
     {-0.693147, -0.693147, -0.693147, -0.693147, -0.693147, -0.693147, -0.693147, -0.693147,
      -0.693147, -0.308400, 0.256018, 0.890608, 1.555738},
     {-0.962299, -0.962299, -0.962299, -0.962299, -0.962299, -0.962299, -0.962299, -0.962299,
      -0.355872, 0.023694, 0.525080, 1.134667, 1.788563},
     {-1.350414, -1.350414, -1.350414, -1.350414, -1.350414, -1.350414, -1.350414, -0.809750,
      -0.260412, 0.134717, 0.595917, 1.190615, 1.838016},
     {-1.818227, -1.818227, -1.818227, -1.818227, -1.818227, -1.818227, -1.312998, -0.803554,
      -0.274014, 0.138036, 0.575540, 1.161796, 1.805572},
     {-2.335619, -2.335619, -2.335619, -2.335619, -2.335619, -1.860478, -1.388962, -0.895401,
      -0.371904, 0.052514, 0.476618, 1.058194, 1.699974},
     {-2.887030, -2.887030, -2.887030, -2.887030, -2.437701, -1.999602, -1.545980, -1.059012,
      -0.536837, -0.104470, 0.312153, 0.891136, 1.531810},
     {-3.463385, -3.463385, -3.463385, -3.036180, -2.626717, -2.208835, -1.763370, -1.278813,
      -0.756613, -0.319472, 0.092961, 0.670488, 1.310540},
     {-4.058573, -4.058573, -3.650543, -3.265523, -2.878194, -2.470085, -2.028206, -1.544556,
      -1.022144, -0.582277, -0.172215, 0.404480, 1.044173},
     {-4.668251, -4.277081, -3.913120, -3.551748, -3.175494, -2.772101, -2.331996, -1.848835,
      -1.326330, -0.884988, -0.476287, 0.099923, 0.739403}},
    {// alpha 0
     {0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000,
      0.470004, 1.067841, 1.716536, 2.388177},
     {0.287682, 0.287682, 0.287682, 0.287682, 0.287682, 0.287682, 0.287682, 0.287682, 0.881738,
      1.325670, 1.856298, 2.477125, 3.135983},
     {0.470004, 0.470004, 0.470004, 0.470004, 0.470004, 0.470004, 0.470004, 0.828044, 1.323222,
      1.748441, 2.249598, 2.859008, 3.512778},
     {0.575364, 0.575364, 0.575364, 0.575364, 0.575364, 0.575364, 0.776414, 1.070964, 1.533123,
      1.952807, 2.444703, 3.050622, 3.702851},
     {0.632523, 0.632523, 0.632523, 0.632523, 0.632523, 0.741206, 0.899883, 1.175202, 1.629425,
      2.048996, 2.538108, 3.142985, 3.794757},
     {0.662376, 0.662376, 0.662376, 0.662376, 0.719569, 0.803010, 0.949993, 1.221048, 1.674145,
      2.094681, 2.582840, 3.187362, 3.838978},
     {0.677643, 0.677643, 0.677643, 0.707202, 0.750477, 0.827260, 0.971554, 1.242093, 1.695424,
      2.116756, 2.604531, 3.208910, 3.860463},
     {0.685365, 0.685365, 0.700461, 0.722679, 0.762372, 0.837560, 0.981384, 1.252101, 1.705758,
      2.127574, 2.615178, 3.219492, 3.871017},
     {0.689249, 0.696899, 0.708216, 0.728570, 0.767385, 0.842233, 0.986051, 1.256969, 1.710844,
      2.132925, 2.620446, 3.224730, 3.876241}},
    {// alpha -1
     {0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000,
      0.584372, 1.224553, 1.892657, 2.573907},
     {0.159178, 0.159178, 0.159178, 0.159178, 0.159178, 0.159178, 0.159178, 0.159178, 0.648671,
      1.172884, 1.738942, 2.373889, 3.039874},
     {0.207285, 0.207285, 0.207285, 0.207285, 0.207285, 0.207285, 0.207285, 0.393310, 0.770812,
      1.256757, 1.796429, 2.420523, 3.081854},
     {0.212727, 0.212727, 0.212727, 0.212727, 0.212727, 0.212727, 0.273282, 0.423528, 0.773875,
      1.248552, 1.780913, 2.402401, 3.062747},
     {0.209888, 0.209888, 0.209888, 0.209888, 0.209888, 0.227940, 0.278105, 0.421174, 0.765418,
      1.236999, 1.767138, 2.388036, 3.048224},
     {0.207532, 0.207532, 0.207532, 0.207532, 0.212551, 0.227770, 0.275943, 0.417696, 0.760663,
      1.231350, 1.760724, 2.381500, 3.041691},
     {0.206313, 0.206313, 0.206313, 0.207661, 0.211975, 0.226653, 0.274450, 0.416066, 0.758831,
      1.229235, 1.758308, 2.379067, 3.039277},
     {0.205707, 0.205707, 0.206093, 0.207298, 0.211498, 0.226071, 0.273819, 0.415493, 0.758265,
      1.228567, 1.757510, 2.378269, 3.038494},
     {0.205377, 0.205518, 0.205892, 0.207093, 0.211282, 0.225841, 0.273597, 0.415332, 0.758134,
      1.228395, 1.757277, 2.378038, 3.038271}},
    {// alpha -2
     {0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000, 0.000000,
      0.693147, 1.386294, 2.079442, 2.772589},
     {0.057158, 0.057158, 0.057158, 0.057158, 0.057158, 0.057158, 0.057158, 0.057158, 0.344840,
      0.846719, 1.456404, 2.110295, 2.784377},
     {0.054324, 0.054324, 0.054324, 0.054324, 0.054324, 0.054324, 0.054324, 0.131378, 0.347271,
      0.792916, 1.380185, 2.024321, 2.693835},
     {0.048687, 0.048687, 0.048687, 0.048687, 0.048687, 0.048687, 0.068304, 0.134697, 0.336139,
      0.767899, 1.349402, 1.991078, 2.659451},
     {0.046282, 0.046282, 0.046282, 0.046282, 0.046282, 0.051219, 0.069424, 0.133773, 0.331568,
      0.759366, 1.339197, 1.980164, 2.648207},
     {0.045453, 0.045453, 0.045453, 0.045453, 0.046691, 0.051448, 0.069396, 0.133271, 0.330010,
      0.756518, 1.335805, 1.976541, 2.644478},
     {0.045172, 0.045172, 0.045172, 0.045482, 0.046697, 0.051423, 0.069317, 0.133076, 0.329471,
      0.755505, 1.334591, 1.975242, 2.643140},
     {0.045071, 0.045071, 0.045148, 0.045455, 0.046667, 0.051386, 0.069270, 0.133000, 0.329269,
      0.755108, 1.334112, 1.974728, 2.642610},
     {0.045030, 0.045050, 0.045127, 0.045434, 0.046644, 0.051362, 0.069246, 0.132969, 0.329186,
      0.754937, 1.333905, 1.974506, 2.642380}},
};
// Bilinear in (log2 m, log2 t), each clamped to the table. A record with a single term
// (N = m + 1) is interpolated between the rows' own single-term nodes instead: the EDF
// changes fastest between one term and two.
constexpr double theo1_lookup(std::size_t a, double x, double y, bool single) noexcept {
  x = x < 1 ? 1 : (x > 9 ? 9 : x);
  x -= 1;
  const auto i = static_cast<std::size_t>(x < 7 ? x : 7);
  const double fx = x - static_cast<double>(i);
  const auto& t = theo1_log_edf[a];
  if (single) // row i is m = 2^(i+1): its t = 1/m node is column 8 - i
    return t[i][8 - i] * (1 - fx) + t[i + 1][7 - i] * fx;
  y = y < -9 ? -9 : (y > 3 ? 3 : y);
  y += 9;
  const auto j = static_cast<std::size_t>(y < 11 ? y : 11);
  const double fy = y - static_cast<double>(j);
  return (t[i][j] * (1 - fx) + t[i + 1][j] * fx) * (1 - fy) +
         (t[i][j + 1] * (1 - fx) + t[i + 1][j + 1] * fx) * fy;
}
} // namespace detail

// Theo1 at factor m (tau = 0.75 m tau0), m even, 2 <= m <= N - 1, alpha 2 to -2:
// interpolated in the table of exact values above; past t = 8, extended along the line
// through t = 4 and 8 (the EDF grows linearly with the record). Past m = 512 the row at
// 512 serves for the FM noises, whose EDF at a given t settles with m; PM noise is not
// covered there (0): its EDF per m keeps changing with m. Within 4% of the exact EDF on
// cells off the table for m >= 8, 5.7% below (white FM at m = 6, N = 10). Not for
// TheoBR, whose spread is wider (README).
constexpr double edf_theo1(std::size_t n_points, std::size_t m, int alpha) noexcept {
  if (m < 2 || m % 2 != 0 || n_points <= m || alpha > 2 || alpha < -2)
    return 0.0;
  if (alpha >= 1 && m > 512)
    return 0.0;
  const auto a = static_cast<std::size_t>(2 - alpha);
  const double mm = static_cast<double>(m);
  const double t = static_cast<double>(n_points - m) / mm;
  const double x = fmath::log(mm) / fmath::ln2;
  const double s = alpha >= 1 ? mm : 1.0;
  const bool single = n_points - m == 1;
  const auto at = [&](double tt) {
    return fmath::exp(detail::theo1_lookup(a, x, fmath::log(tt) / fmath::ln2, single)) * s;
  };
  if (t <= 8)
    return at(t);
  const double e8 = at(8), e4 = at(4);
  return e8 + (e8 - e4) / 4 * (t - 8);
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

// The N-cornered hat: individual variances v_i of the clocks marked in `use` (at least
// three) from their pairwise variances pair[i][j] = var(i - j) (only i != j, both marked,
// are read; the matrix need not be symmetric, pair[i][j] is used for i < j). For
// independent clocks var(i - j) = v_i + v_j, and the least-squares solution over every
// pair of the M' marked clocks has the closed form
//   v_i = (S_i - T / (M' - 1)) / (M' - 2),  S_i = sum_j var(i - j),  T = sum_{i<j} var(i - j)
// (for M' = 3 it is three_cornered_hat). Unmarked clocks get 0; with fewer than three
// marked every result is 0. Like the three-cornered hat, a negative result is reported,
// not clamped: the clock is below what the records resolve, or clocks are correlated.
template <std::size_t M>
constexpr std::array<double, M> n_cornered_hat(const std::array<std::array<double, M>, M>& pair,
                                               const std::array<bool, M>& use) noexcept {
  std::array<double, M> v{};
  std::size_t count = 0;
  for (const bool u : use)
    count += u ? 1 : 0;
  if (count < 3)
    return v;
  std::array<double, M> s{};
  double total = 0.0;
  for (std::size_t i = 0; i < M; ++i)
    for (std::size_t j = i + 1; j < M; ++j) {
      if (!use[i] || !use[j])
        continue;
      s[i] += pair[i][j];
      s[j] += pair[i][j];
      total += pair[i][j];
    }
  const double m = static_cast<double>(count);
  for (std::size_t i = 0; i < M; ++i)
    if (use[i])
      v[i] = (s[i] - total / (m - 1)) / (m - 2);
  return v;
}

} // namespace vtr::stability
