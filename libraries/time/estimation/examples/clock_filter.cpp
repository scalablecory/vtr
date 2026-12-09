// Standalone example: from a measured stability curve to a tuned clock filter. Fits the
// clock model's noise levels to Allan variances (here generated from known levels, so the
// fit can be checked), runs the three-state UD Kalman filter on phase measurements of a
// clock with a frequency offset and drift, and predicts how far the phase can wander in
// an hour of holdover from the filter's own covariance.
#include <array>
#include <cmath>
#include <cstdio>

#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>

using namespace vtr::estimation;
using namespace vtr::linalg;

int main() {
  // An OCXO-like clock measured against GNSS: 2 ns white PM, 1e-12 white FM at 1 s.
  const clock_noise truth{4e-18, 1e-24, 1e-30, 1e-40};
  const double drift = 1e-15; // 1/s
  std::array<avar_point, 8> pts{};
  for (std::size_t i = 0; i < pts.size(); ++i) {
    const double tau = std::pow(4.0, static_cast<double>(i));
    pts[i] = {tau, model_avar(truth, drift, tau), 0.0};
  }
  const noise_fit fit = fit_noise(pts);
  std::printf("fit: r %.3g s^2, q1 %.3g s, q2 %.3g 1/s, drift %.3g 1/s (ok %d)\n", fit.noise.r,
              fit.noise.q1, fit.noise.q2, fit.drift, fit.ok);

  // The filter on 2000 one-second phase readings of a clock 1e-9 fast with that drift.
  const auto f = clock_transition(1.0);
  const auto q = clock_process_noise(fit.noise, 1.0);
  ud_kalman<3> kf;
  kf.init(vector<3>{}, matrix<3, 3>::diagonal({1e-6, 1e-12, 1e-20}));
  const vector<3> h{{1, 0, 0}};
  for (int k = 1; k <= 2000; ++k) {
    const double t = k;
    const double phase = 1e-9 * t + 0.5 * drift * t * t + (k % 2 ? 2e-9 : -2e-9);
    kf.predict(f, q);
    kf.update(h, phase, fit.noise.r);
  }
  const auto& x = kf.state();
  std::printf("filter: frequency %.4g (true %.4g), drift %.3g\n", x[1], 1e-9 + drift * 2000, x[2]);
  // Holdover: the phase variance one hour after the last measurement.
  const double var = predicted_phase_variance(kf.covariance(), fit.noise, 3600.0);
  std::printf("1 h holdover: phase sigma %.3g s\n", std::sqrt(var));
  const bool ok = fit.ok && std::fabs(fit.noise.q1 / truth.q1 - 1) < 1e-6 &&
                  std::fabs(x[1] / (1e-9 + drift * 2000) - 1) < 1e-3;
  return ok ? 0 : 1;
}
