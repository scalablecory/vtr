// What the disciplining loop learns about its own hardware while GNSS is trusted, and
// uses when it is not (design/hardware/gpsdo.md):
//
//   temperature_feedforward  the oscillator's free-running frequency against temperature
//                            (a quadratic about t_ref, servo::learned_feedforward by RLS),
//                            learned in lock from discipline::free_frequency(); its
//                            prediction is cancelled by steering in every mode, reported
//                            with discipline::compensated(), so a temperature swing in
//                            holdover is corrected without GNSS. The temperature terms
//                            have an informative zero prior, and predictions steer only
//                            once the temperature has moved while learning: a constant
//                            temperature teaches nothing about the coefficients.
//   efc_calibration          the EFC gain, from deliberate code steps in acquire (where the
//                            phase is stepped out afterwards anyway): the code is held at
//                            mid-scale minus and plus a span for `hold` seconds each, the
//                            frequency at each is the slope of a line fitted to the phase
//                            samples, and both points go to servo::efc_model::learn.
#pragma once

#include <cstdint>
#include <optional>

#include <vtr/gpsdo/discipline.hpp>
#include <vtr/linalg/linalg.hpp>
#include <vtr/servo/actuator.hpp>

namespace vtr::gpsdo {

struct feedforward_config {
  double t_ref = 25.0;        // temperature the quadratic is taken about, degrees C
  double forgetting = 0.9999; // RLS forgetting per sample (a memory of ~10^4 s)
  int learn_after = 600;      // seconds in lock before learning starts (the loop settles)
  int use_after = 3600;       // seconds of learning before predictions steer
  // Prior standard deviations of the temperature coefficients (an OCXO's tempco is below
  // these): at a constant temperature the features (1, dT, dT^2) are collinear, and
  // without an informative prior the regression would split the oscillator's offset onto
  // the temperature terms (review NM-1). The constant term's prior is uninformative.
  double tempco_prior = 1e-9;   // per K
  double tempco2_prior = 1e-10; // per K^2
  // Predictions steer only once the temperature has moved: its standard deviation over
  // the learning memory has reached this at least once.
  double min_spread = 0.5;        // K
  double max_compensation = 2e-8; // the compensation is clamped to +- this
};

class temperature_feedforward {
public:
  constexpr explicit temperature_feedforward(const feedforward_config& c = {}) noexcept
      : c_(c),
        model_(c.forgetting,
               linalg::vector<3>{{1e6, sq(c.tempco_prior * 1e9), sq(c.tempco2_prior * 1e9)}}) {}

  // Once per second, after discipline::update and the loop's own request: learns from the
  // free-running frequency while locked, and returns the compensation change to apply now
  // (the caller adds it to the actuator request and reports it with
  // discipline::compensated()).
  constexpr double step(const discipline& d, double temperature) noexcept {
    const double dt = temperature - c_.t_ref;
    const linalg::vector<3> features{{1.0, dt, dt * dt}};
    if (d.current_mode() == mode::lock) {
      if (++locked_ > c_.learn_after) {
        // In units of 1e-9, so RLS works on numbers near 1.
        model_.learn(features, d.free_frequency() * 1e9);
        ++learned_;
        // The temperature's spread over the same memory as the regression's.
        const double w = learned_ == 1 ? 1.0 : 1.0 - c_.forgetting;
        const double delta = temperature - mean_t_;
        mean_t_ += w * delta;
        var_t_ = (1 - w) * (var_t_ + w * delta * delta);
        excited_ = excited_ || var_t_ >= c_.min_spread * c_.min_spread;
      }
    } else {
      locked_ = 0; // learning resumes only once the loop has settled again
    }
    if (!active())
      return 0.0;
    // Only the change since the temperature it learned at (its running mean): the
    // frequency at that temperature, the constant and the aging are the loop's. A
    // temperature that stays at the mean needs no compensation whatever the coefficients,
    // and an error in them does not become a frequency level.
    const auto& k = model_.coefficients();
    const double dm = mean_t_ - c_.t_ref;
    double target = -(k[1] * (dt - dm) + k[2] * (dt * dt - dm * dm)) * 1e-9;
    target = target > c_.max_compensation    ? c_.max_compensation
             : target < -c_.max_compensation ? -c_.max_compensation
                                             : target;
    const double change = target - applied_;
    applied_ = target;
    return change;
  }

  // The learned coefficients of y_free = c0 + c1 dT + c2 dT^2 (fractional frequency).
  [[nodiscard]] constexpr linalg::vector<3> coefficients() const noexcept {
    return 1e-9 * model_.coefficients();
  }
  [[nodiscard]] constexpr double compensation() const noexcept { return applied_; }
  // Predictions steer: enough learning, with the temperature having moved.
  [[nodiscard]] constexpr bool active() const noexcept {
    return learned_ >= c_.use_after && excited_;
  }

private:
  static constexpr double sq(double x) noexcept { return x * x; }
  feedforward_config c_;
  servo::learned_feedforward<3> model_;
  int locked_ = 0;
  int learned_ = 0;
  double applied_ = 0.0;
  double mean_t_ = 0.0, var_t_ = 0.0;
  bool excited_ = false;
};

struct calibration_config {
  std::int64_t code_min = 0, code_max = 0; // the DAC range
  double span = 0.25; // the steps: mid-scale -+ span of the half range (normalized)
  int settle = 10;    // seconds after each code change before samples count
  int hold = 120;     // seconds of samples at each code
};

class efc_calibration {
public:
  enum class phase : std::uint8_t { idle, low, high, done };

  constexpr explicit efc_calibration(const calibration_config& c) noexcept : c_(c) {}

  // Starts the procedure; code() is then the code to hold until done.
  constexpr void start() noexcept {
    p_ = phase::low;
    at_ = 0;
    reset_fit();
  }
  [[nodiscard]] constexpr phase state() const noexcept { return p_; }
  [[nodiscard]] constexpr bool running() const noexcept {
    return p_ == phase::low || p_ == phase::high;
  }
  // The code to hold while running.
  [[nodiscard]] constexpr double code() const noexcept {
    const double mid = 0.5 * (static_cast<double>(c_.code_min) + static_cast<double>(c_.code_max));
    const double half = 0.5 * (static_cast<double>(c_.code_max) - static_cast<double>(c_.code_min));
    return p_ == phase::high ? mid + c_.span * half : mid - c_.span * half;
  }

  // One second: `phase_s` the measured phase against GNSS (s) at this second, if a usable
  // sample came. When a hold ends, the frequency at its code is learned into `model`.
  // Returns true when the procedure has finished (the caller resumes the loop).
  constexpr bool step(std::optional<double> phase_s, servo::efc_model& model) noexcept {
    if (!running())
      return p_ == phase::done;
    ++at_;
    if (at_ > c_.settle && phase_s)
      add(static_cast<double>(at_), *phase_s);
    if (at_ < c_.settle + c_.hold)
      return false;
    if (n_ >= 3) {
      const double den = n_ * sxx_ - sx_ * sx_;
      if (den != 0) {
        const double slope = (n_ * sxy_ - sx_ * sy_) / den; // phase per second: frequency
        model.learn(code(), slope);
        ++learned_;
      }
    }
    if (p_ == phase::low) {
      p_ = phase::high;
      at_ = 0;
      reset_fit();
      return false;
    }
    p_ = phase::done;
    return true;
  }
  // Holds whose frequency was learned (2 when both had enough samples).
  [[nodiscard]] constexpr int learned() const noexcept { return learned_; }

private:
  constexpr void reset_fit() noexcept { n_ = sx_ = sy_ = sxx_ = sxy_ = 0; }
  constexpr void add(double t, double y) noexcept {
    n_ += 1;
    sx_ += t;
    sy_ += y;
    sxx_ += t * t;
    sxy_ += t * y;
  }

  calibration_config c_;
  phase p_ = phase::idle;
  int at_ = 0;
  int learned_ = 0;
  double n_ = 0, sx_ = 0, sy_ = 0, sxx_ = 0, sxy_ = 0;
};

} // namespace vtr::gpsdo
