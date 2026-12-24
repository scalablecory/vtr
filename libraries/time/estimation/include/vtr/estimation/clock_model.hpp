// The clock model (Zucca and Tavella, IEEE UFFC 52(2), 2005), in seconds.
//
//   state      x = [phase x (s), fractional frequency y, frequency drift d (1/s)]
//   transition x(t + tau) = F(tau) x(t) + w,  F = [[1, tau, tau^2/2], [0, 1, tau], [0, 0, 1]]
//   noise      three independent Wiener processes: white FM (q1, s), random-walk FM
//              (q2, 1/s) and random-run FM (q3, 1/s^3), whose integrated covariance is
//                Q(tau) = q1 [tau 0 0; 0 0 0; 0 0 0]
//                       + q2 [tau^3/3  tau^2/2  0; tau^2/2  tau  0; 0 0 0]
//                       + q3 [tau^5/20 tau^4/8 tau^3/6; tau^4/8 tau^3/3 tau^2/2;
//                             tau^3/6 tau^2/2 tau]
//   measurement z = x + v, var(v) = r (white PM: receiver noise, capture quantization)
//
// Its Allan variance (for tau a multiple of the sample interval, overlapping or not):
//   sigma_y^2(tau) = 3 r / tau^2 + q1 / tau + q2 tau / 3 + d^2 tau^2 / 2 + q3 tau^3 / 20
// where d is the (deterministic) drift. fit_noise() inverts it from measured AVAR values
// by non-negative least squares, which is how the filter's Q and R come from the data
// rather than from guesses (flicker noises are not in the model; their AVAR is spread
// over the neighbouring terms).
#pragma once

#include <array>
#include <cstddef>

#include <vtr/fmath/fmath.hpp>
#include <vtr/linalg/linalg.hpp>

namespace vtr::estimation {

struct clock_noise {
  double r = 0.0;  // measurement (white PM) variance, s^2
  double q1 = 0.0; // white FM, s
  double q2 = 0.0; // random-walk FM, 1/s
  double q3 = 0.0; // random-run FM, 1/s^3
};

constexpr linalg::matrix<3, 3> clock_transition(double tau) noexcept {
  return {{1.0, tau, tau * tau / 2, 0.0, 1.0, tau, 0.0, 0.0, 1.0}};
}
constexpr linalg::matrix<2, 2> clock_transition2(double tau) noexcept {
  return {{1.0, tau, 0.0, 1.0}};
}

constexpr linalg::matrix<3, 3> clock_process_noise(const clock_noise& n, double tau) noexcept {
  const double t2 = tau * tau, t3 = t2 * tau, t4 = t3 * tau, t5 = t4 * tau;
  linalg::matrix<3, 3> q;
  q(0, 0) = n.q1 * tau + n.q2 * t3 / 3 + n.q3 * t5 / 20;
  q(0, 1) = q(1, 0) = n.q2 * t2 / 2 + n.q3 * t4 / 8;
  q(0, 2) = q(2, 0) = n.q3 * t3 / 6;
  q(1, 1) = n.q2 * tau + n.q3 * t3 / 3;
  q(1, 2) = q(2, 1) = n.q3 * t2 / 2;
  q(2, 2) = n.q3 * tau;
  return q;
}
// The two-state (phase, frequency) model: q3 ignored.
constexpr linalg::matrix<2, 2> clock_process_noise2(const clock_noise& n, double tau) noexcept {
  linalg::matrix<2, 2> q;
  q(0, 0) = n.q1 * tau + n.q2 * tau * tau * tau / 3;
  q(0, 1) = q(1, 0) = n.q2 * tau * tau / 2;
  q(1, 1) = n.q2 * tau;
  return q;
}

// The model's Allan variance at tau.
constexpr double model_avar(const clock_noise& n, double drift, double tau) noexcept {
  return 3 * n.r / (tau * tau) + n.q1 / tau + n.q2 * tau / 3 + drift * drift * tau * tau / 2 +
         n.q3 * tau * tau * tau / 20;
}

struct avar_point {
  double tau = 0.0;
  double avar = 0.0;
  double edf = 0.0; // equivalent degrees of freedom of the estimate (0: equal weights)
};

struct noise_fit {
  clock_noise noise;
  double drift = 0.0; // |d|, from the d^2 tau^2 / 2 term
  bool ok = false;
};

// Fits r, q1, q2, d^2 and q3 >= 0 to K measured Allan variances, minimizing the relative
// error of each point (weighted by sqrt(edf) when given, since an AVAR estimate's
// relative standard deviation is about sqrt(2 / edf)). K >= 5. A point whose avar or tau
// is not positive (a cornered-hat value below what the records resolve, an averaging time
// not reached yet) is skipped; with fewer than five points left the fit is not ok.
template <std::size_t K>
constexpr noise_fit fit_noise(const std::array<avar_point, K>& pts) noexcept {
  static_assert(K >= 5, "fit_noise: at least five averaging times for five coefficients");
  linalg::matrix<K, 5> a;
  linalg::vector<K> b;
  std::size_t used = 0;
  for (const auto& p : pts)
    used += p.avar > 0 && p.tau > 0 ? 1 : 0;
  if (used < 5)
    return {};
  // Column scaling: divide each basis function by its value at the median tau. nnls takes
  // the column with the largest gradient first, which would otherwise follow tau's size;
  // its rank test needs no scaling.
  double tm = 0;
  for (std::size_t k = 0, seen = 0; k < K; ++k)
    if (pts[k].avar > 0 && pts[k].tau > 0 && seen++ == used / 2)
      tm = pts[k].tau;
  const double col_scale[5] = {3 / (tm * tm), 1 / tm, tm / 3, tm * tm / 2, tm * tm * tm / 20};
  for (std::size_t k = 0; k < K; ++k) {
    if (!(pts[k].avar > 0 && pts[k].tau > 0))
      continue; // a zero row: no weight
    const double t = pts[k].tau;
    const double w = (pts[k].edf > 0 ? fmath::sqrt(pts[k].edf) : 1.0) / pts[k].avar;
    a(k, 0) = 3 / (t * t) * w / col_scale[0];
    a(k, 1) = 1 / t * w / col_scale[1];
    a(k, 2) = t / 3 * w / col_scale[2];
    a(k, 3) = t * t / 2 * w / col_scale[3];
    a(k, 4) = t * t * t / 20 * w / col_scale[4];
    b[k] = pts[k].avar * w;
  }
  const auto s = linalg::nnls(a, b);
  noise_fit f;
  f.ok = s.converged;
  f.noise.r = s.x[0] / col_scale[0];
  f.noise.q1 = s.x[1] / col_scale[1];
  f.noise.q2 = s.x[2] / col_scale[2];
  f.drift = fmath::sqrt(s.x[3] / col_scale[3]);
  f.noise.q3 = s.x[4] / col_scale[4];
  return f;
}

// The variance of the phase predicted t seconds ahead from a state with covariance P,
// with no measurements meanwhile (holdover): [F(t) P F(t)^T + Q(t)]_00.
constexpr double predicted_phase_variance(const linalg::matrix<3, 3>& p, const clock_noise& n,
                                          double t) noexcept {
  const auto f = clock_transition(t);
  return (f * p * linalg::transpose(f) + clock_process_noise(n, t))(0, 0);
}

} // namespace vtr::estimation
