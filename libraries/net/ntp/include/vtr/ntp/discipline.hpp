// The clock discipline of the full NTP client (decision 0056), sans-I/O: the combined
// offset of the selected sources in, a step or a new frequency correction out.
//
// In place of RFC 5905's hybrid PLL/FLL (11.3), the local clock is a two-state Kalman
// filter (estimation::ud_kalman over the clock model of estimation/clock_model.hpp):
// x = the disciplined clock's time error (local minus true, s), y = its fractional
// frequency error, with the oscillator's white and random-walk FM as process noise and
// each update's measurement variance from the system jitter. The estimate is steered out
// by state feedback through the frequency correction alone, so the clock slews and never
// runs backwards: the correction is set so that the frequency error becomes -x / T, which
// removes the time error with time constant T (a multiple of the poll interval), and the
// filter is told of the change (a known input). The correction is bounded by
// `max_frequency` (RFC 5905's 500 ppm).
//
// Steps: an offset above `step_threshold` (RFC 5905's 128 ms) is stepped at once while
// `initial_steps` remain (chrony's makestep; the first updates after start), and
// otherwise only once it has persisted for `stepout` (RFC 5905's 900 s watch); one above
// `panic_threshold` after the initial steps is refused (counted, never applied: a clock
// that far off needs an operator). Below the step threshold, an innovation outside
// `gate` standard deviations is held back as a spike; `max_holds` in a row re-open the
// phase variance and are taken (a real change, not a spike).
#pragma once

#include <cstdint>
#include <limits>

#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/ntp/filter.hpp>

namespace vtr::ntp {

// Over zero and finite (false for NaN): the test the configs' valid() apply to a double.
constexpr bool positive_finite(double value) noexcept {
  return value > 0.0 && value <= std::numeric_limits<double>::max();
}

// What a clock_discipline is built with; copied into it.
struct discipline_config {
  // The local oscillator's noise (q1 white FM, s; q2 random-walk FM, 1/s; r unused). The
  // defaults suit a computer's uncompensated crystal: 1e-9 at 1 s, wandering about 2e-7
  // an hour with the temperature.
  estimation::clock_noise noise{.r = 0.0, .q1 = 1e-18, .q2 = 1e-17, .q3 = 0.0};
  double initial_frequency_sigma = 1e-4; // the crystal's tolerance, before any update
  double step_threshold = 0.128;         // s
  unsigned initial_steps = 3;            // updates after start that may step at once
  double stepout = 900.0;                // s an offset above the threshold must persist
  double panic_threshold = 1000.0;       // s
  double max_frequency = 500e-6;         // |correction| bound
  double time_constant_polls = 2.0;      // T = this times the poll interval ...
  double min_time_constant = 4.0;        // ... within these bounds (s)
  double max_time_constant = 8192.0;
  double gate = 5.0;           // innovations beyond this many standard deviations are held
  unsigned max_holds = 3;      // in a row, then taken
  double min_variance = 1e-14; // floor of a measurement's variance (s^2): 100 ns

  // Refuses process noise that is negative or not finite; an initial sigma, step or panic
  // threshold, frequency bound, time-constant factor or bound, gate or variance floor that
  // is not positive and finite; a stepout that is negative or not finite; a panic
  // threshold under the step threshold; a minimum time constant over the maximum; no
  // holds. A clock_discipline built with an invalid config refuses every update.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const auto nonnegative = [](double x) { return x == 0.0 || positive_finite(x); };
    return nonnegative(noise.q1) && nonnegative(noise.q2) &&
           positive_finite(initial_frequency_sigma) && positive_finite(step_threshold) &&
           nonnegative(stepout) && positive_finite(panic_threshold) &&
           panic_threshold >= step_threshold && positive_finite(max_frequency) &&
           positive_finite(time_constant_polls) && positive_finite(min_time_constant) &&
           positive_finite(max_time_constant) && min_time_constant <= max_time_constant &&
           positive_finite(gate) && max_holds > 0 && positive_finite(min_variance);
  }
};

struct adjustment {
  enum class kind : std::uint8_t {
    slewed,  // a new frequency correction (from the update)
    stepped, // the clock steps by `step`, and the correction is `frequency`
    held,    // a spike or an offset waiting out the stepout: nothing changes
    refused, // beyond the panic threshold, or the config is not valid: nothing changes
  } what = kind::held;
  double step = 0.0;      // s, to add to the clock now
  double frequency = 0.0; // the clock's rate correction from now on (+: runs faster)
};

class clock_discipline {
public:
  constexpr explicit clock_discipline(const discipline_config& c = {}) noexcept
      : cfg_(c), valid_(c.valid()), steps_left_(c.initial_steps) {}

  // The combined offset (server minus local, s) measured at local time t, with variance
  // r (s^2), polled every `poll` seconds.
  // Refused (and counted in refusals()) when the config is not valid.
  constexpr adjustment update(instant t, double offset, double r, double poll) noexcept {
    if (!valid_) {
      ++refusals_;
      return {adjustment::kind::refused, 0.0, correction_};
    }
    if (r < cfg_.min_variance)
      r = cfg_.min_variance;
    const double mag = fmath::fabs(offset);
    if (!started_)
      return start(t, offset, r, poll);
    const double dt = to_seconds(t - last_);
    if (dt > 0) {
      kf_.predict(estimation::clock_transition2(dt),
                  estimation::clock_process_noise2(cfg_.noise, dt));
      last_ = t;
    }
    // Large offsets: step, wait out the stepout, or refuse.
    if (mag > cfg_.step_threshold) {
      if (steps_left_ == 0 && mag > cfg_.panic_threshold) {
        ++refusals_;
        return {adjustment::kind::refused, 0.0, correction_};
      }
      if (steps_left_ > 0 || (spike_started_ && to_seconds(t - spike_since_) >= cfg_.stepout))
        return step(t, offset, r, poll);
      if (!spike_started_) {
        spike_started_ = true;
        spike_since_ = t;
      }
      ++held_;
      return {adjustment::kind::held, 0.0, correction_};
    }
    spike_started_ = false;
    if (steps_left_ > 0)
      --steps_left_;
    const linalg::vector<2> h{{1.0, 0.0}};
    const auto inn = kf_.preview(h, -offset, r);
    if (inn.residual * inn.residual > cfg_.gate * cfg_.gate * inn.variance) {
      if (++holds_ < cfg_.max_holds) {
        ++held_;
        return {adjustment::kind::held, 0.0, correction_};
      }
      // A run of large innovations: a change of the path or of the clock, not a spike.
      reopen(r);
    }
    holds_ = 0;
    kf_.update(h, -offset, r);
    ++updates_;
    return steer(poll);
  }

  // The clock was set by someone else (or the engine lost every source): forget the
  // phase, keep the frequency.
  constexpr void reset_phase(double r) noexcept { reopen(r); }

  [[nodiscard]] constexpr double frequency() const noexcept { return correction_; }
  // The correction that would hold the clock's frequency error at zero: `frequency()`
  // without the part that is steering out the time error. What chrony reports as the
  // frequency (with the opposite sign: chrony's is the clock's own error).
  [[nodiscard]] constexpr double frequency_estimate() const noexcept {
    return correction_ - kf_.state()[1];
  }
  // The filter's time error (local minus true, s) and frequency error estimates, and
  // their standard deviations, at the last update.
  [[nodiscard]] constexpr double time_error() const noexcept { return kf_.state()[0]; }
  [[nodiscard]] constexpr double frequency_error() const noexcept { return kf_.state()[1]; }
  [[nodiscard]] constexpr double time_sigma() const noexcept {
    return fmath::sqrt(kf_.variance(0));
  }
  [[nodiscard]] constexpr double frequency_sigma() const noexcept {
    return fmath::sqrt(kf_.variance(1));
  }
  // The standard deviation of the time error `t` seconds after the last update with no
  // measurement meanwhile: the covariance propagated through the clock model.
  [[nodiscard]] constexpr double phase_sigma_after(double t) const noexcept {
    const auto p = kf_.covariance();
    const auto q = estimation::clock_process_noise2(cfg_.noise, t);
    const double v = p(0, 0) + 2 * t * p(0, 1) + t * t * p(1, 1) + q(0, 0);
    return v > 0 ? fmath::sqrt(v) : 0.0;
  }
  // The offset (server minus local, s) the filter expects a perfect server to show at t.
  [[nodiscard]] constexpr double predicted_offset(instant t) const noexcept {
    const auto& x = kf_.state();
    return -(x[0] + x[1] * to_seconds(t - last_));
  }
  [[nodiscard]] constexpr bool started() const noexcept { return started_; }
  [[nodiscard]] constexpr std::uint64_t updates() const noexcept { return updates_; }
  [[nodiscard]] constexpr std::uint64_t steps() const noexcept { return steps_; }
  [[nodiscard]] constexpr std::uint64_t held() const noexcept { return held_; }
  [[nodiscard]] constexpr std::uint64_t refusals() const noexcept { return refusals_; }
  [[nodiscard]] constexpr const discipline_config& config() const noexcept { return cfg_; }

private:
  constexpr adjustment start(instant t, double offset, double r, double poll) noexcept {
    started_ = true;
    last_ = t;
    const double sf = cfg_.initial_frequency_sigma;
    linalg::matrix<2, 2> p0{{r, 0.0, 0.0, sf * sf}};
    if (fmath::fabs(offset) > cfg_.step_threshold && steps_left_ > 0) {
      --steps_left_;
      ++steps_;
      kf_.init(linalg::vector<2>{{0.0, 0.0}}, p0);
      return {adjustment::kind::stepped, offset, correction_};
    }
    if (steps_left_ > 0)
      --steps_left_;
    kf_.init(linalg::vector<2>{{-offset, 0.0}}, p0);
    ++updates_;
    return steer(poll);
  }
  constexpr adjustment step(instant t, double offset, double r, double poll) noexcept {
    (void)poll;
    if (steps_left_ > 0)
      --steps_left_;
    ++steps_;
    spike_started_ = false;
    holds_ = 0;
    last_ = t;
    // After the step the time error is the measurement's; the frequency is kept.
    auto x = kf_.state();
    linalg::matrix<2, 2> p0{{r, 0.0, 0.0, kf_.variance(1)}};
    kf_.init(linalg::vector<2>{{0.0, x[1]}}, p0);
    return {adjustment::kind::stepped, offset, correction_};
  }
  constexpr void reopen(double r) noexcept {
    const auto x = kf_.state();
    const double sf = kf_.variance(1);
    linalg::matrix<2, 2> p0{{r + x[0] * x[0], 0.0, 0.0, sf}};
    kf_.init(x, p0);
    holds_ = 0;
  }
  constexpr adjustment steer(double poll) noexcept {
    double tc = cfg_.time_constant_polls * poll;
    tc = tc < cfg_.min_time_constant ? cfg_.min_time_constant : tc;
    tc = tc > cfg_.max_time_constant ? cfg_.max_time_constant : tc;
    const auto x = kf_.state();
    // Make the frequency error -x / T: change the correction by the difference.
    double next = correction_ - (x[0] / tc + x[1]);
    if (next > cfg_.max_frequency)
      next = cfg_.max_frequency;
    if (next < -cfg_.max_frequency)
      next = -cfg_.max_frequency;
    const double du = next - correction_;
    correction_ = next;
    kf_.shift(linalg::vector<2>{{0.0, du}});
    return {adjustment::kind::slewed, 0.0, correction_};
  }

  discipline_config cfg_;
  bool valid_; // cfg_.valid(), at construction: false refuses every update
  estimation::ud_kalman<2> kf_{};
  instant last_{}, spike_since_{};
  double correction_ = 0.0;
  unsigned steps_left_;
  unsigned holds_ = 0;
  bool started_ = false, spike_started_ = false;
  std::uint64_t updates_ = 0, steps_ = 0, held_ = 0, refusals_ = 0;
};

} // namespace vtr::ntp
