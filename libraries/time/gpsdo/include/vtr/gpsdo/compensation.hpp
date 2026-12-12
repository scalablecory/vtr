// What the disciplining loop learns about its own hardware while GNSS is trusted, and
// uses when it is not (design/hardware/gpsdo.md):
//
//   temperature_feedforward  the oscillator's free-running frequency against temperature
//                            (a quadratic about t_ref, servo::learned_feedforward by RLS),
//                            learned in lock from discipline::free_frequency(); its
//                            prediction is cancelled by steering in every mode, reported
//                            with discipline::compensated(), so a temperature swing in
//                            holdover is corrected without GNSS. The regression is on
//                            differences (decision 0055): the means of the frequency, dT
//                            and dT^2 over blocks of `block` seconds, each minus the block
//                            `lag_blocks` earlier, with a constant term. The oscillator's
//                            level drops out, and its aging (a frequency that changes by
//                            the same amount every second) becomes the constant, aging
//                            times the lag, instead of leaking onto the temperature
//                            terms during a swing (review M3T-1). It learns only while the
//                            temperature moves (its spread over the regression's memory
//                            at least min_spread); at a constant temperature the
//                            differences of the features are zero and only the aging term
//                            moves. The temperature terms' covariance is capped (a bound
//                            on how fast they move, not a zero-mean prior).
//   efc_calibration          the EFC gain, from deliberate code steps in acquire (where the
//                            phase is stepped out afterwards anyway): the code is held at
//                            mid-scale minus and plus a span for `hold` seconds each, the
//                            frequency at each is the slope of a line fitted to the phase
//                            samples, and both points go to servo::efc_model::learn.
//   efc_dither               the EFC gain measured in lock instead (decision 0055): a small
//                            square wave on the code, reported to the loop as a
//                            perturbation, and the phase regressed on the code's integral.
#pragma once

#include <array>
#include <cstddef>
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
  int use_after = 3600;       // seconds of learning (while the temperature moves) to steer
  // Caps on the temperature coefficients' covariance, per-parameter standard deviations
  // (an OCXO's tempco is below these): they bound how far one update moves them. They
  // are not a zero-mean prior: nothing pulls the coefficients back (review M3T-16).
  double tempco_prior = 1e-9;   // per K
  double tempco2_prior = 1e-10; // per K^2
  // Learning happens only while the temperature's standard deviation over the learning
  // memory is at least this (review NM-1, M3T-1).
  double min_spread = 0.5;        // K
  double max_compensation = 2e-8; // the compensation is clamped to +- this
  // The differenced regression (decision 0055): block means of `block` seconds, each
  // differenced with the one `lag_blocks` blocks earlier (30 minutes by default; long
  // enough for a room's swing to move the temperature, short enough that the block ring
  // stays small).
  int block = 60;      // s, 1 or more
  int lag_blocks = 30; // 1 to max_lag_blocks
  static constexpr int max_lag_blocks = 64;
};

class temperature_feedforward {
public:
  constexpr explicit temperature_feedforward(const feedforward_config& c = {}) noexcept
      : c_(sanitized(c)),
        model_(block_forgetting(c_),
               linalg::vector<3>{{1e6, sq(c.tempco_prior * 1e9), sq(c.tempco2_prior * 1e9)}}) {}

  // Once per second, after discipline::update and the loop's own request: learns from the
  // free-running frequency while locked, and returns the compensation change to apply now
  // (the caller adds it to the actuator request and reports it with
  // discipline::compensated()). A non-finite temperature teaches nothing, restarts the
  // block ring and leaves the compensation as it is.
  constexpr double step(const discipline& d, double temperature) noexcept {
    if (!fmath::isfinite(temperature)) {
      restart_blocks();
      return 0.0;
    }
    const double dt = temperature - c_.t_ref;
    if (d.current_mode() == mode::lock) {
      if (++locked_ > c_.learn_after) {
        // The temperature's spread over the same memory as the regression's.
        const double w = ++seen_ == 1 ? 1.0 : 1.0 - c_.forgetting;
        const double delta = temperature - mean_t_;
        mean_t_ += w * delta;
        var_t_ = (1 - w) * (var_t_ + w * delta * delta);
        // In units of 1e-9, so RLS works on numbers near 1.
        accumulate(d.free_frequency() * 1e9, dt, var_t_ >= c_.min_spread * c_.min_spread);
      }
    } else {
      locked_ = 0; // learning resumes only once the loop has settled again
      restart_blocks();
    }
    if (!active())
      return 0.0;
    if (!referenced_) {
      ref_t_ = temperature;
      referenced_ = true;
    }
    // Only the change since a reference temperature, the one at which it became active:
    // the frequency there, the constant and the aging are the loop's, and the
    // compensation starts at 0 instead of stepping the frequency the loop has locked to.
    // A temperature that stays at the reference needs no compensation whatever the
    // coefficients, and an error in them does not become a frequency level. The
    // reference is held: it used to be the running mean, but over a memory of 1e4 s the
    // mean of a six-hour swing itself swings by +-0.65 K, and the moving reference put a
    // quarter of the swing back into the frequency (a holdover 0.75 us off in the +-2 K
    // room, against 6 ns held).
    const auto& k = model_.coefficients();
    const double dm = ref_t_ - c_.t_ref;
    double target = -(k[1] * (dt - dm) + k[2] * (dt * dt - dm * dm)) * 1e-9;
    target = target > c_.max_compensation    ? c_.max_compensation
             : target < -c_.max_compensation ? -c_.max_compensation
                                             : target;
    const double change = target - applied_;
    applied_ = target;
    return change;
  }

  // The learned model of the free-running frequency, y_free = y0 + a t + c1 dT + c2 dT^2:
  // (a, c1, c2), the aging per second and the temperature coefficients (fractional
  // frequency per K and per K^2). The level y0 is the loop's, not learned.
  [[nodiscard]] constexpr linalg::vector<3> coefficients() const noexcept {
    auto k = 1e-9 * model_.coefficients();
    k[0] /= static_cast<double>(c_.block) * static_cast<double>(c_.lag_blocks);
    return k;
  }
  [[nodiscard]] constexpr double compensation() const noexcept { return applied_; }
  // Predictions steer: enough learning (in seconds), all of it with the temperature moving.
  [[nodiscard]] constexpr bool active() const noexcept {
    return learned_ * c_.block >= c_.use_after;
  }

private:
  static constexpr double sq(double x) noexcept { return x * x; }
  static constexpr feedforward_config sanitized(feedforward_config c) noexcept {
    c.block = c.block < 1 ? 1 : c.block;
    c.lag_blocks = c.lag_blocks < 1 ? 1
                   : c.lag_blocks > feedforward_config::max_lag_blocks
                       ? feedforward_config::max_lag_blocks
                       : c.lag_blocks;
    return c;
  }
  // The per-second forgetting compounded over a block: the same memory in seconds.
  static constexpr double block_forgetting(const feedforward_config& c) noexcept {
    double l = 1.0;
    for (int i = 0; i < c.block; ++i)
      l *= c.forgetting;
    return l;
  }
  constexpr void restart_blocks() noexcept {
    in_block_ = 0;
    blocks_ = 0;
    excited_block_ = true;
    sum_ = {};
  }
  // One locked second into the current block; a full block is differenced with the one
  // lag_blocks earlier and learned from if the temperature moved throughout.
  constexpr void accumulate(double y, double dt, bool excited) noexcept {
    sum_[0] += y;
    sum_[1] += dt;
    sum_[2] += dt * dt;
    excited_block_ = excited_block_ && excited;
    if (++in_block_ < c_.block)
      return;
    const double n = static_cast<double>(c_.block);
    const linalg::vector<3> mean{{sum_[0] / n, sum_[1] / n, sum_[2] / n}};
    auto& slot = ring_[static_cast<std::size_t>(blocks_ % c_.lag_blocks)];
    if (blocks_ >= c_.lag_blocks && excited_block_) {
      const linalg::vector<3> h{{1.0, mean[1] - slot[1], mean[2] - slot[2]}};
      model_.learn(h, mean[0] - slot[0]);
      ++learned_;
    }
    slot = mean;
    ++blocks_;
    in_block_ = 0;
    excited_block_ = true;
    sum_ = {};
  }

  feedforward_config c_;
  servo::learned_feedforward<3> model_;
  std::int64_t locked_ = 0;  // 64 bits: an int wraps after 68 years (review M3T-12)
  std::int64_t seen_ = 0;    // locked seconds past learn_after
  std::int64_t learned_ = 0; // blocks learned from
  double applied_ = 0.0;
  double mean_t_ = 0.0, var_t_ = 0.0;
  double ref_t_ = 0.0; // the compensation's reference temperature, held once active
  bool referenced_ = false;
  // The block ring: (frequency, dT, dT^2) means, 1e-9 units for the frequency.
  std::array<linalg::vector<3>, feedforward_config::max_lag_blocks> ring_{};
  linalg::vector<3> sum_{};
  std::int64_t blocks_ = 0; // full blocks since the ring restarted
  int in_block_ = 0;
  bool excited_block_ = true;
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

struct dither_config {
  // The dither's size as a fractional frequency (codes from the model's gain at start,
  // rounded, at least one). The output phase carries a triangle of +- amplitude *
  // half_period / 2 (+-3 ns by default): the price of measuring the gain in lock.
  double amplitude = 1e-10;
  int half_period = 60;        // s at each sign; well below the loop time constant
  int windows = 32;            // complete periods per gain estimate
  double max_gain_step = 0.05; // the most one estimate moves the model's gain (fraction)
  // The estimate's memory, in estimates: each new one weighs the earlier sums by
  // 1 - 1/memory, so a gain that changes (the EFC's aging, the varactor's temperature)
  // is followed within a few times this many estimates (32 hours by default) instead
  // of as 1/n. 0: every period since start() counts alike.
  int memory = 16;
};

// The EFC gain measured while the loop runs (decision 0055): a square wave of +- A codes
// (period 2 half_period) is added to the loop's code and reported to the loop as a
// perturbation (discipline::perturbed), which the filter predicts and the steering leaves
// alone; the measured phase then carries g times the integral D of the code (the loop's
// own plus the dither, code-seconds, from the period's first code), g the true gain. The
// regressor is the whole code, not the square wave alone, so steering that moves in step
// with the dither (a loop that fights part of it) does not bias the estimate. In each
// period the phase is regressed on D with an offset and a
// frequency of its own (what the oscillator does on its own), so only the part of D a
// line does not explain (D') counts: g = sum(D' . z) / sum(D' . D') over the periods. The
// square wave makes D' large; the loop's slow steering adds little to it. A period with a
// missing or unused sample is discarded whole. Every `windows` periods the model's gain at
// the mean code is moved toward the estimate over the periods since start(), the older
// fading with `memory` (by at most max_gain_step, with servo::efc_model::set_gain), and
// the dither is resized from it.
class efc_dither {
public:
  constexpr explicit efc_dither(const dither_config& c) noexcept : c_(sanitized(c)) {}

  // Starts at the loop's code, the amplitude from the model's gain there. Returns the code
  // change to apply now (and to report through the model); 0 if the model has no usable
  // gain, and then it does not run.
  constexpr double start(double code, const servo::efc_model& model) noexcept {
    if (running_)
      return 0.0;
    if (!resize(code, model))
      return 0.0;
    running_ = true;
    i_ = 0;
    reset_window();
    reset_estimate();
    num_all_ = den_all_ = 0;
    const double change = -a_ - offset_;
    offset_ = -a_;
    return change;
  }
  // Stops; the dither offset returns to 0. Returns the code change to apply.
  constexpr double stop() noexcept {
    running_ = false;
    const double change = -offset_;
    offset_ = 0.0;
    return change;
  }
  [[nodiscard]] constexpr bool running() const noexcept { return running_; }
  // The code offset the dither adds this second.
  [[nodiscard]] constexpr double offset() const noexcept { return offset_; }

  // One second, after the DAC held the loop's code `code` plus offset() through it:
  // `phase_s` the phase measured at its end (s), only if the loop used the sample. Returns
  // the code change to apply for the next second. When `windows` periods have been
  // collected, the model's gain at their mean code moves toward the estimate.
  constexpr double step(std::optional<double> phase_s, double code,
                        servo::efc_model& model) noexcept {
    if (!running_)
      return 0.0;
    if (!phase_s || !fmath::isfinite(*phase_s) || !fmath::isfinite(code)) {
      window_ok_ = false;
    } else if (window_ok_) {
      if (i_ == 0) {
        z0_ = *phase_s;
        c0_ = code + offset_;
      }
      // The code integral through this second, relative to the period's first code.
      d_ += code + offset_ - c0_;
      const double i = i_, z = *phase_s - z0_;
      s_[0] += i;
      s_[1] += i * i;
      s_[2] += d_;
      s_[3] += i * d_;
      s_[4] += d_ * d_;
      s_[5] += z;
      s_[6] += i * z;
      s_[7] += d_ * z;
    }
    code_sum_ += code;
    ++code_n_;
    const int p = 2 * c_.half_period;
    if (++i_ < p)
      return next_offset();
    // A period ends: D' . z and D' . D', D' the part of D the line (1, i) does not explain.
    if (window_ok_) {
      const double n = p;
      const double det = n * s_[1] - s_[0] * s_[0];
      // a . b less its projection on (1, i): a.b - [a.1 a.i] (X^T X)^-1 [b.1 b.i]^T.
      const auto project = [&](double a1, double ai, double b1, double bi) {
        return (s_[1] * a1 * b1 - s_[0] * (a1 * bi + ai * b1) + n * ai * bi) / det;
      };
      num_ += s_[7] - project(s_[2], s_[3], s_[5], s_[6]);
      den_ += s_[4] - project(s_[2], s_[3], s_[2], s_[3]);
      ++used_;
      ++in_estimate_;
    } else {
      ++discarded_;
    }
    i_ = 0;
    reset_window();
    if (in_estimate_ >= c_.windows) {
      // The periods since start(), the earlier ones fading by 1 - 1/memory per estimate
      // (the estimate does not depend on the model, so the model's changes in between do
      // not matter).
      const double keep = c_.memory > 0 ? 1.0 - 1.0 / c_.memory : 1.0;
      num_all_ = keep * num_all_ + num_;
      den_all_ = keep * den_all_ + den_;
      gain_ = num_all_ / den_all_;
      const double at = code_sum_ / static_cast<double>(code_n_);
      if (fmath::isfinite(gain_)) {
        // At most max_gain_step of the model's gain per estimate. The loop runs on the
        // model: the filter has not yet learned the part of the last dither step the old
        // model got wrong, and once the dither's steps are right that error no longer
        // alternates, so the filter must learn it as a frequency error of one sign. A
        // 17% change at once left 1.1e-11 of it and threw the twin's loop out of lock.
        const double now = model.gain_per_code(at);
        const double step = fmath::fabs(now) * c_.max_gain_step;
        const double g =
            gain_ > now + step ? now + step : (gain_ < now - step ? now - step : gain_);
        model.set_gain(at, g);
        ++learned_;
      }
      reset_estimate();
      // The next estimate with the dither resized from the updated model (kept if the
      // model has no usable gain now).
      resize(at, model);
    }
    return next_offset();
  }

  // Model updates made, the estimate (frequency per code, over the periods since start
  // within the memory), and the periods used and discarded.
  [[nodiscard]] constexpr int learned() const noexcept { return learned_; }
  [[nodiscard]] constexpr double last_gain() const noexcept { return gain_; }
  [[nodiscard]] constexpr std::int64_t periods_used() const noexcept { return used_; }
  [[nodiscard]] constexpr std::int64_t periods_discarded() const noexcept { return discarded_; }
  // The dither's amplitude in codes.
  [[nodiscard]] constexpr double amplitude_codes() const noexcept { return a_; }

private:
  static constexpr dither_config sanitized(dither_config c) noexcept {
    c.half_period = c.half_period < 2 ? 2 : c.half_period; // a line fits 2 points exactly
    c.windows = c.windows < 1 ? 1 : c.windows;
    c.memory = c.memory < 0 ? 0 : c.memory;
    c.amplitude = fmath::isfinite(c.amplitude) ? fmath::fabs(c.amplitude) : 0.0;
    c.max_gain_step =
        c.max_gain_step > 0.0 && fmath::isfinite(c.max_gain_step) ? c.max_gain_step : 0.05;
    return c;
  }
  // The amplitude in whole codes for the configured frequency; false if the model's gain
  // is not usable.
  constexpr bool resize(double code, const servo::efc_model& model) noexcept {
    const double g = fmath::fabs(model.gain_per_code(code));
    if (!(g > 0.0) || !fmath::isfinite(g))
      return false;
    double a = c_.amplitude / g;
    a = a > 1e9 ? 1e9 : a; // finite and in range before the conversion
    a = static_cast<double>(static_cast<std::int64_t>(a + 0.5));
    a_ = a < 1.0 ? 1.0 : a;
    return true;
  }
  constexpr double next_offset() noexcept {
    const double next = i_ < c_.half_period ? -a_ : a_;
    const double change = next - offset_;
    offset_ = next;
    return change;
  }
  constexpr void reset_window() noexcept {
    window_ok_ = true;
    d_ = 0;
    z0_ = 0;
    c0_ = 0;
    s_ = {};
  }
  constexpr void reset_estimate() noexcept {
    num_ = den_ = 0;
    code_sum_ = 0;
    code_n_ = 0;
    in_estimate_ = 0;
  }

  dither_config c_;
  bool running_ = false;
  double a_ = 0, offset_ = 0;
  int i_ = 0; // second within the period
  bool window_ok_ = true;
  double d_ = 0, z0_ = 0, c0_ = 0;
  // The period's sums: i, i^2, D, iD, D^2, z, iz, Dz.
  std::array<double, 8> s_{};
  double num_ = 0, den_ = 0, code_sum_ = 0;
  double num_all_ = 0, den_all_ = 0; // the periods since start(), fading with c_.memory
  std::int64_t code_n_ = 0;
  int in_estimate_ = 0;
  int learned_ = 0;
  double gain_ = 0;
  std::int64_t used_ = 0, discarded_ = 0;
};

} // namespace vtr::gpsdo
