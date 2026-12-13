// A model of one oscillator against a PPS reference: its fractional frequency offset now,
// its linear drift (aging), and, where its temperature is measured, a quadratic
// temperature coefficient, learned by recursive least squares (estimation::rls) from the
// frequency of each interval between pulses:
//
//   y = y0 + d (t - t0) + c1 (T - Tref) + c2 (T - Tref)^2
//
// The time and the temperature regressors are scaled (t in units of `time_scale`, T in
// kelvin) so the problem stays well conditioned. With aging in the model, a temperature
// swing is not mistaken for aging nor aging for a temperature coefficient (the confusion
// of review M3T-1). c1 and c2 start at zero with prior standard deviation `tempco_sigma`,
// which caps their covariance (estimation::rls): while the temperature does not move
// they take only small steps, but nothing pulls them back to zero, and a constant
// temperature offset from Tref is collinear with y0. Without a temperature the model
// is y0 and d only (`no_temperature`).
#pragma once

#include <cstdint>

#include <vtr/estimation/regression.hpp>
#include <vtr/linalg/linalg.hpp>

namespace vtr::oscillator {

struct model_config {
  double time_scale = 86400.0; // s per unit of the drift regressor
  double temp_ref = 25.0;      // C
  double y0_sigma = 1e-5;      // prior standard deviations
  double drift_sigma = 1e-9;   // per time_scale
  double tempco_sigma = 1e-8;  // per K
  double tempco2_sigma = 1e-9; // per K^2
  double lambda = 1.0;         // forgetting factor per update (1: none)
  double phase_noise = 2e-9;   // s, the standard deviation of one phase sample
};

inline constexpr double no_temperature = -1000.0;

class model {
public:
  constexpr explicit model(const model_config& c = {}) noexcept
      : cfg_(c), rls_(linalg::vector<4>{{0.0, 0.0, 0.0, 0.0}},
                      linalg::vector<4>{{c.y0_sigma * c.y0_sigma, c.drift_sigma * c.drift_sigma,
                                         c.tempco_sigma * c.tempco_sigma,
                                         c.tempco2_sigma * c.tempco2_sigma}},
                      c.lambda) {}

  // The phase (s, oscillator minus reference) at the pulse at time t (s), and the
  // temperature (C) over the interval since the last one (no_temperature: not measured).
  constexpr void pulse(double t, double phase, double temperature = no_temperature) noexcept {
    if (have_ && t > last_t_) {
      const double y = (phase - last_phase_) / (t - last_t_);
      const double mid = 0.5 * (t + last_t_);
      const double u = (mid - t0_) / cfg_.time_scale;
      const double dt = temperature == no_temperature ? 0.0 : temperature - cfg_.temp_ref;
      // Whitened by the noise of the interval's frequency, sqrt(2) phase_noise / interval
      // (rls takes unit measurement variance).
      const double s = (t - last_t_) / (1.4142135623730951 * cfg_.phase_noise);
      rls_.update(linalg::vector<4>{{s, s * u, s * dt, s * dt * dt}}, y * s);
      ++updates_;
    }
    if (!have_)
      t0_ = t;
    have_ = true;
    last_t_ = t;
    last_phase_ = phase;
  }

  // The frequency offset predicted at time t and temperature T.
  [[nodiscard]] constexpr double frequency(double t,
                                           double temperature = no_temperature) const noexcept {
    const auto& th = rls_.theta();
    const double u = (t - t0_) / cfg_.time_scale;
    const double dt = temperature == no_temperature ? 0.0 : temperature - cfg_.temp_ref;
    return th[0] + th[1] * u + th[2] * dt + th[3] * dt * dt;
  }
  // Drift per second, and the temperature coefficients.
  [[nodiscard]] constexpr double drift() const noexcept {
    return rls_.theta()[1] / cfg_.time_scale;
  }
  [[nodiscard]] constexpr double tempco() const noexcept { return rls_.theta()[2]; }
  [[nodiscard]] constexpr double tempco2() const noexcept { return rls_.theta()[3]; }
  [[nodiscard]] constexpr std::uint64_t updates() const noexcept { return updates_; }

private:
  model_config cfg_;
  estimation::rls<4> rls_;
  double t0_ = 0.0, last_t_ = 0.0, last_phase_ = 0.0;
  bool have_ = false;
  std::uint64_t updates_ = 0;
};

} // namespace vtr::oscillator
