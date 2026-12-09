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
