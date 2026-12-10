// Feedback control for clock disciplining.
//
//   pi_controller   u = kp e + ki sum(e tau), with output limits, anti-windup by
//                   back-calculation (the integrator is corrected by the amount the
//                   output was clipped, so it never winds past what the actuator can
//                   do), a slew limit on the output change per update, and bumpless
//                   changes of gains or mode (the integrator is reloaded so the output
//                   is continuous).
//   pi_gains        gains for a type-2 loop (phase error in, frequency correction out)
//                   from its time constant and damping: kp = 2 zeta wn, ki = wn^2,
//                   wn = 1 / T. Time constants from about 10 s (acquire) to 10^4 s
//                   (an OCXO locked to GNSS) are typical.
//   rate_limiter    bounds how fast a commanded value may change.
#pragma once

#include <vtr/fmath/fmath.hpp>

namespace vtr::servo {

struct pi_gains {
  double kp = 0.0; // 1/s for phase (s) in, fractional frequency out
  double ki = 0.0; // 1/s^2
  // A loop with time constant t (s) and damping zeta (0.707: a little overshoot,
  // 1: critically damped).
  static constexpr pi_gains from_time_constant(double t,
                                               double zeta = 0.70710678118654752) noexcept {
    const double wn = 1.0 / t;
    return {2 * zeta * wn, wn * wn};
  }
};

class pi_controller {
public:
  constexpr pi_controller(pi_gains g, double u_min, double u_max, double max_step) noexcept
      : g_(g), lo_(u_min), hi_(u_max), max_step_(max_step) {}

  // One update with error e (setpoint - measurement) after tau seconds. Returns the
  // output to apply. A non-finite error or interval (an upstream 0/0) is refused: the
  // last output is held and the state is unchanged, so one bad input does not latch the
  // loop at NaN (review NM-8).
  constexpr double update(double e, double tau) noexcept {
    if (!fmath::isfinite(e) || !fmath::isfinite(tau) || tau < 0)
      return out_;
    integral_ += g_.ki * e * tau;
    double u = g_.kp * e + integral_;
    // Slew limit relative to the last output, then the absolute limits.
    if (u > out_ + max_step_)
      u = out_ + max_step_;
    if (u < out_ - max_step_)
      u = out_ - max_step_;
    if (u > hi_)
      u = hi_;
    if (u < lo_)
      u = lo_;
    // Back-calculation: keep the integrator consistent with what was actually applied
    // (a no-op when nothing was clipped).
    integral_ = u - g_.kp * e;
    out_ = u;
    return u;
  }

  // New gains without a jump in the output for the same error.
  constexpr void set_gains(pi_gains g, double e) noexcept {
    g_ = g;
    integral_ = out_ - g_.kp * e;
  }
  // Takes over from another controller or a manual setting: the next update starts from
  // output u (bumpless transfer).
  constexpr void set_output(double u, double e) noexcept {
    out_ = u;
    integral_ = u - g_.kp * e;
  }
  constexpr void set_limits(double u_min, double u_max, double max_step) noexcept {
    lo_ = u_min;
    hi_ = u_max;
    max_step_ = max_step;
  }
  [[nodiscard]] constexpr double output() const noexcept { return out_; }
  [[nodiscard]] constexpr double integral() const noexcept { return integral_; }
  [[nodiscard]] constexpr const pi_gains& gains() const noexcept { return g_; }

private:
  pi_gains g_;
  double lo_, hi_, max_step_;
  double integral_ = 0.0;
  double out_ = 0.0;
};

class rate_limiter {
public:
  constexpr explicit rate_limiter(double max_rate) noexcept : max_rate_(max_rate) {}
  // Moves toward target by at most max_rate * dt.
  constexpr double step(double target, double dt) noexcept {
    const double lim = max_rate_ * dt;
    const double d = target - value_;
    value_ += d > lim ? lim : (d < -lim ? -lim : d);
    return value_;
  }
  constexpr void reset(double v) noexcept { value_ = v; }
  [[nodiscard]] constexpr double value() const noexcept { return value_; }

private:
  double max_rate_;
  double value_ = 0.0;
};

} // namespace vtr::servo
