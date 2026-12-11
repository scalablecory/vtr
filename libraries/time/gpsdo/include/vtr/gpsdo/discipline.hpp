// The GPSDO's disciplining loop: estimation, integrity, mode and steering, independent of
// the actuator (decision 0032; design/hardware/gpsdo.md, "Operating modes").
//
// State (Kalman, UD form): x the output's phase error against GNSS (s), y the total
// fractional frequency (the free-running oscillator plus the steering applied), d the
// frequency drift (1/s). Each second:
//   1. predict one interval;
//   2. a valid PPS phase sample (plus the output's accumulated phase steps) is assessed by
//      the source monitor (outlier, step, noise) and, if usable, updates the filter;
//   3. the mode advances (warm-up, acquire, lock, holdover, recovery);
//   4. outside warm-up a frequency correction is requested that removes the estimated
//      frequency error and pulls the phase in with time constant T (state feedback:
//      y_target = -x / T - d tau / 2), limited in slew and range; in acquire a phase error
//      above step_threshold is removed once by stepping the output instead.
// The caller turns the requested change into actuator settings (EFC code, NCO addend)
// and reports what was actually applied with applied(), which shifts the estimated
// frequency by that known amount.
//
// The loop time constant comes from the stabilities: below the crossover where the
// GNSS PPS's Allan deviation meets the oscillator's, the oscillator is better and should
// be trusted; above it, GNSS. crossover_time() finds it from the two noise models.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/gpsdo/monitor.hpp>
#include <vtr/gpsdo/pps.hpp>

namespace vtr::gpsdo {

enum class mode : std::uint8_t { warmup, acquire, lock, holdover, recovery };

struct discipline_config {
  double tau = 1.0;               // update interval, s
  estimation::clock_noise ocxo{}; // the oscillator's q1, q2, q3 (r unused)
  // While warming up the oscillator is far from its steady-state model (its drift itself
  // changes by ~1e-12/s^2): the filter uses this inflated noise until warm-up ends.
  estimation::clock_noise warmup_noise{0.0, 1e-22, 1e-24, 1e-23};
  double gross_gate = 1e-9;          // before lock: reject only NIS beyond this tail
  double measurement_variance = 0.0; // the PPS phase measurement's variance, s^2
  double tc_acquire = 30.0;          // loop time constants, s
  double tc_lock = 1000.0;
  double tc_recovery = 300.0;
  double max_steer = 1e-6;         // steering range, fractional frequency
  double max_slew = 1e-9;          // largest steering change per second
  double recovery_max_freq = 5e-9; // frequency offset allowed while slewing phase out
  double step_threshold = 1e-6;    // acquire: step the output above this phase error
  double lock_phase = 100e-9;      // lock: |phase| below this ...
  double lock_freq = 1e-10;        // ... and |frequency| below this ...
  int lock_dwell = 300;            // ... for this many seconds
  int warmup_min = 60;             // seconds before warm-up may end
  int warmup_max = 3600;
  double warmup_drift = 5e-13; // warm-up ends when the frequency estimate changed by
                               // less than this per second over the last 600 s
  int holdover_after = 5;      // seconds without a usable sample before holdover
  // Temperature-driven frequency wander (review NM-17, decision 0047): with a measured
  // temperature (update(s, celsius)), the free-running frequency may move by up to
  // tempco_bound per kelvin of change. Each interval's random-walk FM grows by
  // (tempco_bound * dT/dt)^2 and its random-run FM by (tempco_bound * d2T/dt2)^2, the
  // derivatives from exponential smoothers over temperature_smoothing seconds (so a
  // quantized sensor's steps spread out) and clamped (to max_temperature_rate, and that
  // over the smoothing time for the curvature, so a sensor glitch cannot open the filter
  // wide). 0 (the default) leaves the model as configured. Set it to the oscillator's
  // tempco after compensation (the feed-forward's residual), not before, once one is
  // active.
  double tempco_bound = 0.0;          // per K
  double temperature_smoothing = 60.0; // s
  double max_temperature_rate = 0.01; // K/s
  monitor_config monitor{};
};

struct discipline_output {
  mode m = mode::warmup;
  double request = 0.0;    // the steering change to apply now (fractional frequency)
  double phase_step = 0.0; // move the output phase by this now (s), 0 normally
  double phase = 0.0;      // estimated output phase error (s)
  double frequency = 0.0;  // estimated total frequency error
  double drift = 0.0;
  double sigma_phase = 0.0; // standard deviation of the phase estimate (s)
  fault last_fault = fault::none;
  bool used = false; // the sample updated the filter
};

class discipline {
public:
  explicit discipline(const discipline_config& c) noexcept
      : c_(c), monitor_(c.monitor), gross_gate_(robust::nis_gate(1, c.gross_gate)) {
    kf_.init(linalg::vector<3>{}, linalg::matrix<3, 3>::diagonal({1e-6, 1e-12, 1e-18}));
  }

  // One interval with the oscillator's temperature (degrees C) measured at its end: the
  // frequency may wander with it (discipline_config::tempco_bound). A non-finite reading
  // is ignored.
  discipline_output update(const phase_sample& s, double celsius) noexcept {
    if (fmath::isfinite(celsius)) {
      if (!have_temperature_) {
        smoothed_t_ = celsius;
        have_temperature_ = true;
      }
      // An exponential smoother (weight w per interval) lags a ramp of rate r by
      // L = r tau (1 - w) / w once settled: the lag gives the rate, without the sensor's
      // quantization steps. w <= 1/2, so the division is safe.
      // The same once more on the rate gives its change (the curvature).
      const double span = c_.temperature_smoothing > 2 * c_.tau ? c_.temperature_smoothing : 2 * c_.tau;
      const double w = c_.tau / span;
      const double gain = w / ((1.0 - w) * c_.tau);
      smoothed_t_ += w * (celsius - smoothed_t_);
      const double rate = (celsius - smoothed_t_) * gain;
      smoothed_rate_ += w * (rate - smoothed_rate_);
      const double curvature = (rate - smoothed_rate_) * gain;
      const double max_curvature = c_.max_temperature_rate / span;
      temperature_rate_ = fmath::fabs(rate) < c_.max_temperature_rate ? fmath::fabs(rate)
                                                                      : c_.max_temperature_rate;
      temperature_curvature_ =
          fmath::fabs(curvature) < max_curvature ? fmath::fabs(curvature) : max_curvature;
    }
    return update(s);
  }

  discipline_output update(const phase_sample& s) noexcept {
    discipline_output out;
    const auto f = estimation::clock_transition(c_.tau);
    // While warming up the oscillator is far from its model: the looser one.
    auto n = m_ == mode::warmup ? c_.warmup_noise : c_.ocxo;
    if (c_.tempco_bound > 0.0) {
      // The frequency may move by up to tempco_bound * dT/dt per second, and its drift by
      // tempco_bound * d2T/dt2: random-walk FM and random-run FM of those sizes for the
      // interval (review NM-17). The drift's change matters most: it peaks where the
      // temperature turns, and the rate is zero there.
      const double dy = c_.tempco_bound * temperature_rate_ * c_.tau;
      const double dd = c_.tempco_bound * temperature_curvature_ * c_.tau;
      n.q2 += dy * dy / c_.tau;
      n.q3 += dd * dd / c_.tau;
    }
    kf_.predict(f, estimation::clock_process_noise(n, c_.tau));
    ++seconds_;
    bool used = false;
    if (s.valid) {
      const double z = s.phase + output_offset_;
      const linalg::vector<3> h{{1, 0, 0}};
      if (!started_) { // the first sample sets the phase estimate
        auto x = kf_.state();
        x[0] = z;
        kf_.set_state(x);
        started_ = true;
      }
      const auto inn = kf_.preview(h, z, c_.measurement_variance);
      if (judging()) {
        const verdict v = monitor_.assess(inn);
        out.last_fault = v.kind;
        if (v.reacquire) {
          // The source settled at a new offset: accept it deliberately, re-aligning the
          // phase and the frequency to the residual line, and re-opening the frequency
          // and drift uncertainty (what went wrong may have been the model itself).
          auto x = kf_.state();
          x[0] += v.offset;
          x[1] += v.rate / c_.tau;
          kf_.init(x, linalg::matrix<3, 3>::diagonal({c_.measurement_variance * 4, 1e-18, 1e-26}));
          monitor_.accept();
        } else if (v.use) {
          kf_.update(h, z, c_.measurement_variance);
          used = true;
        }
      } else if (inn.residual * inn.residual / inn.variance <= gross_gate_) {
        // Not yet converged: the NIS is not meaningful, only gross outliers are refused.
        kf_.update(h, z, c_.measurement_variance);
        used = true;
        rejected_run_ = 0;
      } else if (++rejected_run_ >= c_.holdover_after) {
        // Before lock a run of gross rejections means the estimate, not the source, is
        // wrong (a warm-up the model did not foresee): restart the phase on the data.
        auto x = kf_.state();
        x[0] = z;
        kf_.init(x, linalg::matrix<3, 3>::diagonal({c_.measurement_variance * 4, 1e-14, 1e-20}));
        rejected_run_ = 0;
        used = true;
      } else {
        out.last_fault = fault::outlier;
      }
    }
    since_good_ = used ? 0 : since_good_ + 1;
    advance_mode(used);
    // Control.
    const auto& x = kf_.state();
    if (m_ == mode::acquire && !stepped_ && fmath::fabs(x[0]) > c_.step_threshold) {
      out.phase_step = -x[0];
      output_offset_ += out.phase_step;
      kf_.shift(linalg::vector<3>{{out.phase_step, 0, 0}});
      stepped_ = true;
    }
    if (m_ != mode::warmup) {
      const double tc = m_ == mode::acquire ? c_.tc_acquire
                                            : (m_ == mode::recovery ? c_.tc_recovery : c_.tc_lock);
      double target = -kf_.state()[0] / tc - kf_.state()[2] * c_.tau / 2;
      const double lim = m_ == mode::recovery ? c_.recovery_max_freq : c_.max_steer;
      target = target > lim ? lim : (target < -lim ? -lim : target);
      // The deliberate perturbation (perturbed()) is not the loop's to remove.
      double change = target - (kf_.state()[1] - perturbation_);
      change = change > c_.max_slew ? c_.max_slew : (change < -c_.max_slew ? -c_.max_slew : change);
      // Keep the loop's own steering in range.
      const double own = steer_ - perturbation_;
      if (own + change > c_.max_steer)
        change = c_.max_steer - own;
      if (own + change < -c_.max_steer)
        change = -c_.max_steer - own;
      out.request = change;
    }
    out.m = m_;
    out.used = used;
    const auto& xs = kf_.state();
    out.phase = xs[0];
    out.frequency = xs[1];
    out.drift = xs[2];
    out.sigma_phase = fmath::sqrt(kf_.variance(0));
    return out;
  }

  // The steering change actually applied for the coming interval (what the actuator
  // realized, from its model): the estimated frequency moves by it.
  void applied(double change) noexcept {
    steer_ += change;
    kf_.shift(linalg::vector<3>{{0, change, 0}});
  }
  // A steering change that cancels a predicted change of the free-running frequency (a
  // feed-forward, such as temperature_feedforward's): it counts in steering(), but the
  // estimated frequency does not move, since the disturbance it cancels moves the true
  // frequency the other way. What the prediction misses the measurements correct.
  void compensated(double change) noexcept { steer_ += change; }
  // A deliberate frequency offset held on top of the loop's own steering, such as
  // efc_dither's square wave (the change in it, as the actuator model realizes it): the
  // filter predicts it, as with applied(), but the steering does not remove it (with
  // applied() the loop would steer it back out the next second), and it counts in
  // steering(), so free_frequency() does not see it.
  void perturbed(double change) noexcept {
    steer_ += change;
    perturbation_ += change;
    kf_.shift(linalg::vector<3>{{0, change, 0}});
  }
  // The actuator model changed (efc_dither learned a gain): the unchanged perturbation is
  // now worth y. Nothing moved, so the filter's frequency stays; only what the steering
  // leaves alone does. Without this the old model's value would stay in it after the
  // dither stops, as a frequency offset the loop never removes.
  void relabel_perturbation(double y) noexcept {
    steer_ += y - perturbation_;
    perturbation_ = y;
  }
  [[nodiscard]] double perturbation() const noexcept { return perturbation_; }
  // The free-running frequency: the estimated total less the steering held.
  [[nodiscard]] double free_frequency() const noexcept { return kf_.state()[1] - steer_; }

  [[nodiscard]] mode current_mode() const noexcept { return m_; }
  [[nodiscard]] double steering() const noexcept { return steer_; }
  [[nodiscard]] double output_offset() const noexcept { return output_offset_; }
  [[nodiscard]] const estimation::ud_kalman<3>& filter() const noexcept { return kf_; }
  // The predicted phase error standard deviation t seconds from now with no measurement
  // (a holdover bound: 3 sigma covers 99.7% if the noise model holds).
  [[nodiscard]] double holdover_sigma(double t) const noexcept {
    return fmath::sqrt(estimation::predicted_phase_variance(kf_.covariance(), c_.ocxo, t));
  }

private:
  // The monitor judges the source once the filter has converged on it (after the first
  // lock); before that the innovations do not test the source, only the start-up.
  [[nodiscard]] bool judging() const noexcept { return locked_once_; }

  void advance_mode(bool used) noexcept {
    switch (m_) {
    case mode::warmup: {
      // The frequency estimate every 60 s; its change over 600 s is the settled drift
      // (far less noisy than the drift state under the loose warm-up model).
      if (seconds_ % 60 == 0 && started_) {
        y_hist_[hist_n_ % y_hist_.size()] = kf_.state()[1];
        ++hist_n_;
      }
      bool settled = false;
      if (hist_n_ > y_hist_.size() - 1) {
        const double newest = y_hist_[(hist_n_ - 1) % y_hist_.size()];
        const double oldest = y_hist_[hist_n_ % y_hist_.size()];
        settled = fmath::fabs(newest - oldest) / (60.0 * static_cast<double>(y_hist_.size() - 1)) <
                  c_.warmup_drift;
      }
      if (seconds_ >= c_.warmup_max || (seconds_ >= c_.warmup_min && settled))
        m_ = mode::acquire;
      break;
    }
    case mode::acquire:
    case mode::recovery:
      if (since_good_ >= c_.holdover_after) {
        m_ = mode::holdover;
        dwell_ = 0;
        break;
      }
      if (fmath::fabs(kf_.state()[0]) < c_.lock_phase && fmath::fabs(kf_.state()[1]) < c_.lock_freq)
        ++dwell_;
      else
        dwell_ = 0;
      if (dwell_ >= c_.lock_dwell) {
        m_ = mode::lock;
        locked_once_ = true;
      }
      break;
    case mode::lock:
      if (since_good_ >= c_.holdover_after) {
        m_ = mode::holdover;
        dwell_ = 0;
      }
      break;
    case mode::holdover:
      if (used) {
        m_ = mode::recovery;
        dwell_ = 0;
      }
      break;
    }
  }

  discipline_config c_;
  estimation::ud_kalman<3> kf_;
  source_monitor monitor_;
  mode m_ = mode::warmup;
  std::int64_t seconds_ = 0;
  int since_good_ = 0;
  int dwell_ = 0;
  int rejected_run_ = 0;
  std::array<double, 11> y_hist_{}; // 600 s of frequency estimates, one per minute
  std::size_t hist_n_ = 0;
  double gross_gate_;
  bool started_ = false;
  bool stepped_ = false;
  bool locked_once_ = false;
  double steer_ = 0.0;
  double output_offset_ = 0.0;
  double perturbation_ = 0.0; // perturbed()'s offset now
  bool have_temperature_ = false;
  double smoothed_t_ = 0.0;
  double smoothed_rate_ = 0.0;
  double temperature_rate_ = 0.0;      // |dT/dt|, K/s, smoothed and clamped
  double temperature_curvature_ = 0.0; // |d2T/dt2|, K/s^2, smoothed and clamped
};

// The averaging time where the PPS measurement's Allan variance (white PM r plus the
// receiver's own white FM, if any) equals the oscillator's: the natural loop time
// constant. Bisection in log tau over [1, 1e6] s.
constexpr double crossover_time(const estimation::clock_noise& gnss,
                                const estimation::clock_noise& osc) noexcept {
  auto diff = [&](double tau) {
    return estimation::model_avar(gnss, 0.0, tau) - estimation::model_avar(osc, 0.0, tau);
  };
  double lo = 1.0, hi = 1e6;
  if (diff(lo) <= 0)
    return lo; // the PPS is better even at 1 s
  if (diff(hi) >= 0)
    return hi;
  for (int i = 0; i < 100; ++i) {
    const double mid = fmath::sqrt(lo * hi);
    (diff(mid) > 0 ? lo : hi) = mid;
  }
  return fmath::sqrt(lo * hi);
}

// The free-running phase of the oscillator: the measured phase minus the phase the
// steering contributed (the integral of the applied corrections). Holdover backtesting
// (stability::holdover) must run on this, causally, not on the steered phase.
class steering_ledger {
public:
  // Steering y_applied held for dt seconds after the sample just taken.
  constexpr void record(double y_applied, double dt) noexcept { integral_ += y_applied * dt; }
  // The free-running phase for a measured (steered) phase.
  [[nodiscard]] constexpr double free_phase(double measured) const noexcept {
    return measured - integral_;
  }
  [[nodiscard]] constexpr double integral() const noexcept { return integral_; }

private:
  double integral_ = 0.0;
};

} // namespace vtr::gpsdo
