// A two-DAC EFC actuator: a fine DAC steers, a coarse DAC recentres it without a
// frequency step (the GPSDO HAT's control voltage, design/hardware/gpsdo.md).
//
// Model. The oscillator's control voltage is the sum of a coarse DAC behind a heavy
// first-order low-pass filter (time constant tau_c) and a fine DAC attenuated to a narrow
// span, whose own filter is fast against the update interval. Everything is kept in fine
// codes: one coarse code moves the pin by r fine codes, r the coarse-to-fine step ratio
// (a resistor ratio: both paths reach the same pin, so the oscillator's own nonlinearity
// scales both alike and r does not depend on where on the tuning curve the unit sits). A
// requested fractional frequency correction y becomes x = y / g_f fine codes (g_f the
// nominal fractional frequency of one fine code) about the starting state (coarse at its
// start code, fine at mid-scale).
//
// Recentring. When the fine request comes within `margin` (a fraction of the fine
// half-span) of either end, the coarse code moves by dc toward recentring the fine one,
// and the fine request is reduced by r_est dc as the coarse step arrives: the
// compensation o is filtered by the same first-order filter as the coarse path, and each
// interval's fine request uses o's average over the interval (exact for the filter:
// average = target + (state - target) (1 - exp(-dt/tau_c)) tau_c / dt). With r_est and
// tau_c exact, the frequency averaged over every interval is the request to within the
// fine quantization, so the phase is continuous; within the step's first interval the
// error is at most r dc g_f (dt / tau_c) / 2 (the fine path holds the average while the
// coarse one rises). The alternative, a coarse step small enough that its uncompensated
// transient is below the bound, cannot work here: one coarse code is r fine codes (about
// 6e-11 on the HAT), far above any useful bound.
//
// What is left is the error of the model: a ratio off by dr leaves a frequency step of
// g_f dr dc that the loop then removes; a time constant off by a fraction e leaves a
// transient peaking at about g_f r dc e / e_Euler. Each step is sized so that
//   g_f (1 + e_g) |dc| (k_sigma sigma_r + r (tau_uncertainty / e_Euler + dt / (2 tau_c)))
//     <= excursion_bound
// (e_g the fine gain's relative uncertainty; at least one code: a coarse code cannot be
// split), so the excursion is bounded by the ratio's current uncertainty and the steps
// grow as the estimate converges. Dither adds up to one fine code on top. Steps are at
// least `window` seconds apart; a recentring continues step by step until the fine offset
// is within one coarse step of mid-scale.
//
// Calibration. The ratio is estimated online from the frequency measured around each
// step (observe(): the oscillator's mean fractional frequency over the last update's
// interval, for example from consecutive PPS phase differences). Over `window` seconds
// before and after a step, z = y_measured - g_f (fine code - mid) is regressed on
// [1, t, v], v the coarse code at the pin (the modelled filter output averaged over each
// interval): the free-running oscillator plus the loop's steering appear as a level and a
// slope, and the coefficient of v is g_f r. Subtracting the fine codes actually applied
// removes the loop's reaction to a ratio error (which would otherwise hide it); an error
// in g_f only scales each correction (r_obs = r_used + (g_true / g_f) (r - r_used)), so
// the estimate's fixed point is the true ratio. Each estimate, with its variance from the
// regression's residuals, is fused with the prior by inverse variance. calibrate() makes
// a step of a chosen size (at warm-up, before the loop is locked) to learn the ratio
// faster than the recentring steps allow.
//
// Saturation. Codes stay within their ranges (never wrap): a fine request beyond the fine
// range is clamped and reported as saturated (high or low on the request's side), which
// happens for good only when the coarse code is at its limit too; range() gives the
// corrections reachable with the coarse code's remaining room, for the servo's limits
// (anti-windup).
//
// Numerics (decision 0032): codes are exact integers; the model (ratio, filter states,
// regression) is double.
#pragma once

#include <cstdint>

#include <vtr/fmath/fmath.hpp>
#include <vtr/linalg/linalg.hpp>
#include <vtr/servo/actuator.hpp>

namespace vtr::servo {

struct two_dac_config {
  // Code ranges, inclusive. The fine DAC's mid-scale (possibly a half code) is its zero.
  std::int64_t coarse_min = 0, coarse_max = 0;
  std::int64_t fine_min = 0, fine_max = 0;
  std::int64_t coarse_start = 0;      // the coarse code at construction, settled at the pin
  double fine_gain = 0.0;             // nominal fractional frequency of one fine code (nonzero)
  double fine_gain_uncertainty = 0.1; // bound on fine_gain's relative error (< 1)
  double ratio = 0.0;                 // prior r: one coarse code in fine codes (> 0)
  double ratio_sigma = 0.0;           // its 1-sigma uncertainty (0: known, never learned)
  double tau_coarse = 0.0;            // the coarse path's filter time constant, s (0: none)
  double tau_uncertainty = 0.0;       // relative error of tau_coarse that steps must tolerate
  double margin = 0.25;               // recentre within this fraction of the half-span of an end
  double excursion_bound = 0.0;       // fractional frequency a recentring step may disturb (> 0)
  double k_sigma = 3.0;               // the ratio's uncertainty counted in sigmas for the bound
  double window = 0.0;                // s: measured before and after each step; step spacing
  std::int64_t max_coarse_step = 1;   // the largest coarse move in one step (>= 1)
  unsigned frac_bits = 16;            // sigma-delta resolution of the fine request (<= 30)
};

enum class two_dac_status : std::uint8_t {
  ok,
  saturated_high, // the request is above what the codes can give (fine clamped)
  saturated_low,
  invalid_config, // the configuration was refused: the start codes are held
};

struct two_dac_codes {
  std::int64_t coarse = 0;
  std::int64_t fine = 0;
  two_dac_status status = two_dac_status::ok;
};

template <unsigned Order = 1>
class two_dac_actuator {
public:
  // Reachable corrections (fractional frequency), for a servo's output limits.
  struct span {
    double lo, hi;
  };

  [[nodiscard]] static constexpr bool valid(const two_dac_config& c) noexcept {
    if (c.frac_bits > 30)
      return false;
    const double half = 0.5 * (static_cast<double>(c.fine_max) - static_cast<double>(c.fine_min));
    // Fine codes scaled by 2^frac_bits stay well inside int64.
    const double lim = static_cast<double>(std::int64_t{1} << (61 - c.frac_bits));
    return c.coarse_min <= c.coarse_start && c.coarse_start <= c.coarse_max &&
           c.fine_min < c.fine_max && fmath::fabs(static_cast<double>(c.fine_min)) < lim &&
           fmath::fabs(static_cast<double>(c.fine_max)) < lim && fmath::isfinite(c.fine_gain) &&
           c.fine_gain != 0.0 && fmath::isfinite(c.fine_gain_uncertainty) &&
           c.fine_gain_uncertainty >= 0.0 && c.fine_gain_uncertainty < 1.0 &&
           fmath::isfinite(c.ratio) && c.ratio > 0.0 && fmath::isfinite(c.ratio_sigma) &&
           c.ratio_sigma >= 0.0 && fmath::isfinite(c.tau_coarse) && c.tau_coarse >= 0.0 &&
           fmath::isfinite(c.tau_uncertainty) && c.tau_uncertainty >= 0.0 && c.margin > 0.0 &&
           c.margin < 1.0 && fmath::isfinite(c.excursion_bound) && c.excursion_bound > 0.0 &&
           fmath::isfinite(c.k_sigma) && c.k_sigma > 0.0 && fmath::isfinite(c.window) &&
           c.window > 0.0 && c.max_coarse_step >= 1 &&
           // one coarse step must fit inside the band that triggers no recentring
           c.ratio <= (1.0 - c.margin) * half;
  }

  constexpr explicit two_dac_actuator(const two_dac_config& c) noexcept
      : cfg_(c), ok_(valid(c)), sd_(c.fine_min, c.fine_max, c.frac_bits <= 30 ? c.frac_bits : 30),
        coarse_(c.coarse_start < c.coarse_min
                    ? c.coarse_min
                    : (c.coarse_start > c.coarse_max ? c.coarse_max : c.coarse_start)),
        c_filt_(static_cast<double>(coarse_)), ratio_(c.ratio),
        ratio_var_(c.ratio_sigma * c.ratio_sigma),
        mid_(0.5 * (static_cast<double>(c.fine_min) + static_cast<double>(c.fine_max))),
        half_(0.5 * (static_cast<double>(c.fine_max) - static_cast<double>(c.fine_min))) {
    last_ = {coarse_, mid_code(), ok_ ? two_dac_status::ok : two_dac_status::invalid_config};
  }

  // The codes for fractional frequency correction y over the next dt seconds (the codes
  // are held that long). A non-finite y or dt, or dt <= 0, holds the last codes and is
  // counted (rejected_requests).
  constexpr two_dac_codes update(double y, double dt) noexcept {
    if (!ok_)
      return last_;
    if (!fmath::isfinite(y) || !fmath::isfinite(dt) || !(dt > 0.0)) {
      ++rejected_requests_;
      sample_.valid = false;
      return last_;
    }
    dt_ = dt;
    advance_events();
    // The coarse path over [now, now + dt]: a coarse step arrives through the filter, and
    // the fine compensation follows the same exponential (interval averages, exactly).
    double w = 0.0, e = 0.0; // interval-average and end weights of the old filter state
    if (cfg_.tau_coarse > 0.0) {
      const double q = dt / cfg_.tau_coarse;
      e = fmath::exp(-q);
      w = -fmath::expm1(-q) / q;
    }
    const double target_c = static_cast<double>(coarse_);
    const double c_avg = target_c + (c_filt_ - target_c) * w;
    c_filt_ = target_c + (c_filt_ - target_c) * e;
    const double o_avg = o_target_ + (o_filt_ - o_target_) * w;
    o_filt_ = o_target_ + (o_filt_ - o_target_) * e;
    o_avg_ = o_avg;

    // The fine request, clamped to the fine range (never wrapped).
    const double off = y / cfg_.fine_gain - o_avg;
    request_offset_ = off;
    double req = mid_ + off;
    two_dac_status st = two_dac_status::ok;
    const auto fmin = static_cast<double>(cfg_.fine_min), fmax = static_cast<double>(cfg_.fine_max);
    if (!(req <= fmax)) { // also catches an overflow to infinity
      req = fmax;
      st = cfg_.fine_gain > 0 ? two_dac_status::saturated_high : two_dac_status::saturated_low;
    } else if (!(req >= fmin)) {
      req = fmin;
      st = cfg_.fine_gain > 0 ? two_dac_status::saturated_low : two_dac_status::saturated_high;
    }
    const std::int64_t fine = sd_.next(to_fixed(req));

    // What observe() will attribute the next measurement to.
    const double t_mid = now_ + 0.5 * dt;
    if (phase_ == phase::idle) {
      sample_.valid = false;
    } else {
      sample_.valid = true;
      sample_.post = phase_ == phase::post;
      sample_.t = (t_mid - (sample_.post ? event_time_ : pre_anchor_)) / cfg_.window;
      sample_.v = c_avg - static_cast<double>(c_before_);
      sample_.fine_offset = static_cast<double>(fine) - mid_;
    }
    now_ += dt;
    last_ = {coarse_, fine, st};
    return last_;
  }

  // The oscillator's mean fractional frequency over the interval of the last update
  // (whatever the reference: a constant offset cancels). Used only around recentring
  // steps, to learn the ratio; returns whether it was used. A non-finite value is
  // refused and counted; one measurement per update (later ones are ignored).
  constexpr bool observe(double y_measured) noexcept {
    if (!sample_.valid)
      return false;
    if (!fmath::isfinite(y_measured)) {
      ++rejected_observations_;
      sample_.valid = false;
      return false;
    }
    double z = y_measured - cfg_.fine_gain * sample_.fine_offset;
    if (!z_ref_set_) {
      z_ref_ = z; // keeps the sums of z^2 near the scale of the variations
      z_ref_set_ = true;
    }
    z -= z_ref_;
    (sample_.post ? post_ : pre_).add(sample_.t, sample_.v, z);
    sample_.valid = false;
    return true;
  }

  // A deliberate coarse step of dc codes (signed) for calibration, outside the excursion
  // bound: taken after the next window of measurements, reduced so the coarse code stays
  // in range and the fine one stays out of the recentring margin. False if a recentring
  // is in progress or dc is 0.
  constexpr bool calibrate(std::int64_t dc) noexcept {
    if (!ok_ || dc == 0 || phase_ != phase::idle)
      return false;
    forced_dc_ = dc;
    start_pre();
    return true;
  }

  // The current estimate of r and its 1-sigma uncertainty.
  [[nodiscard]] constexpr double ratio() const noexcept { return ratio_; }
  [[nodiscard]] constexpr double ratio_sigma() const noexcept { return fmath::sqrt(ratio_var_); }
  // The frequency excursion bound for a step of dc coarse codes with the current estimate.
  [[nodiscard]] constexpr double step_excursion(std::int64_t dc) const noexcept {
    return per_code_excursion() * static_cast<double>(dc < 0 ? -dc : dc);
  }
  // The largest step the bound allows now (at least one code, at most max_coarse_step).
  [[nodiscard]] constexpr std::int64_t bounded_step() const noexcept {
    const double pc = per_code_excursion();
    if (!(pc > 0.0))
      return cfg_.max_coarse_step;
    const double n = cfg_.excursion_bound / pc;
    if (n >= static_cast<double>(cfg_.max_coarse_step))
      return cfg_.max_coarse_step;
    return n < 1.0 ? 1 : static_cast<std::int64_t>(n);
  }
  // Corrections reachable with the coarse code's remaining room (the model's view).
  [[nodiscard]] constexpr span range() const noexcept {
    const double cr = static_cast<double>(coarse_);
    const double lo = static_cast<double>(cfg_.fine_min) - mid_ + o_target_ +
                      ratio_ * (static_cast<double>(cfg_.coarse_min) - cr);
    const double hi = static_cast<double>(cfg_.fine_max) - mid_ + o_target_ +
                      ratio_ * (static_cast<double>(cfg_.coarse_max) - cr);
    return cfg_.fine_gain > 0 ? span{cfg_.fine_gain * lo, cfg_.fine_gain * hi}
                              : span{cfg_.fine_gain * hi, cfg_.fine_gain * lo};
  }
  // The correction the last codes give in the model (for back-calculation).
  [[nodiscard]] constexpr double realized() const noexcept {
    return cfg_.fine_gain * (static_cast<double>(last_.fine) - mid_ + o_avg_);
  }
  // The last fine request relative to mid-scale, in fine codes, before clamping.
  [[nodiscard]] constexpr double fine_offset() const noexcept { return request_offset_; }
  [[nodiscard]] constexpr bool recentring() const noexcept { return phase_ != phase::idle; }
  [[nodiscard]] constexpr const two_dac_codes& last() const noexcept { return last_; }
  [[nodiscard]] constexpr bool configured() const noexcept { return ok_; }
  [[nodiscard]] constexpr std::uint64_t steps() const noexcept { return steps_; }
  [[nodiscard]] constexpr std::uint64_t ratio_updates() const noexcept { return fits_; }
  [[nodiscard]] constexpr std::uint64_t rejected_fits() const noexcept { return rejected_fits_; }
  [[nodiscard]] constexpr std::uint64_t rejected_requests() const noexcept {
    return rejected_requests_;
  }
  [[nodiscard]] constexpr std::uint64_t rejected_observations() const noexcept {
    return rejected_observations_;
  }

private:
  enum class phase : std::uint8_t { idle, pre, post };

  // Sums for the least-squares fit z = a + b t + k v.
  struct moments {
    double n = 0, t = 0, v = 0, z = 0, tt = 0, tv = 0, tz = 0, vv = 0, vz = 0, zz = 0;
    constexpr void add(double ti, double vi, double zi) noexcept {
      n += 1;
      t += ti;
      v += vi;
      z += zi;
      tt += ti * ti;
      tv += ti * vi;
      tz += ti * zi;
      vv += vi * vi;
      vz += vi * zi;
      zz += zi * zi;
    }
    // Every t becomes t + a and every v becomes v + b.
    constexpr void shift(double a, double b) noexcept {
      tt += 2 * a * t + n * a * a;
      vv += 2 * b * v + n * b * b;
      tv += b * t + a * v + n * a * b;
      tz += a * z;
      vz += b * z;
      t += n * a;
      v += n * b;
    }
    constexpr moments& operator+=(const moments& o) noexcept {
      n += o.n;
      t += o.t;
      v += o.v;
      z += o.z;
      tt += o.tt;
      tv += o.tv;
      tz += o.tz;
      vv += o.vv;
      vz += o.vz;
      zz += o.zz;
      return *this;
    }
  };

  struct sample {
    double t = 0, v = 0, fine_offset = 0;
    bool post = false, valid = false;
  };

  [[nodiscard]] constexpr std::int64_t mid_code() const noexcept {
    // floor of the mid-scale (exact for any range: no overflow in the sum)
    return cfg_.fine_min + (cfg_.fine_max - cfg_.fine_min) / 2;
  }
  [[nodiscard]] constexpr std::int64_t to_fixed(double code) const noexcept {
    const double v = code * static_cast<double>(std::int64_t{1} << cfg_.frac_bits);
    auto r = static_cast<std::int64_t>(v); // toward zero
    const double rem = v - static_cast<double>(r);
    if (rem >= 0.5)
      ++r;
    else if (rem < -0.5)
      --r;
    return r;
  }
  // Per coarse code: the ratio's uncertainty, the filter time constant's, and the slope of
  // the coarse step within the first interval (the fine path holds its average there).
  [[nodiscard]] constexpr double per_code_excursion() const noexcept {
    constexpr double e_euler = 2.718281828459045;
    const double slope = cfg_.tau_coarse > 0.0 ? 0.5 * dt_ / cfg_.tau_coarse : 0.0;
    return fmath::fabs(cfg_.fine_gain) * (1.0 + cfg_.fine_gain_uncertainty) *
           (cfg_.k_sigma * fmath::sqrt(ratio_var_) +
            ratio_ * (cfg_.tau_uncertainty / e_euler + slope));
  }
  [[nodiscard]] constexpr double trigger() const noexcept { return (1.0 - cfg_.margin) * half_; }

  constexpr void start_pre() noexcept {
    phase_ = phase::pre;
    phase_start_ = now_;
    pre_anchor_ = now_;
    pre_ = {};
    post_ = {};
    z_ref_set_ = false;
    c_before_ = coarse_;
  }

  // The recentring step for the current fine offset: toward mid-scale, no further than
  // one coarse step short of it, within the bound and the coarse range.
  [[nodiscard]] constexpr std::int64_t choose_step() const noexcept {
    const double want = request_offset_ / ratio_; // coarse codes that would recentre
    double mag = want < 0 ? -want : want;
    if (!(mag >= 1.0))
      return 0;
    const auto bound = static_cast<double>(bounded_step());
    mag = mag > bound ? bound : mag;
    auto n = static_cast<std::int64_t>(mag);
    const std::int64_t room = want > 0 ? cfg_.coarse_max - coarse_ : coarse_ - cfg_.coarse_min;
    n = n > room ? room : n;
    return want > 0 ? n : -n;
  }

  // A calibration step, reduced to the coarse range and so that the fine offset after it
  // stays inside the band that does not trigger recentring.
  [[nodiscard]] constexpr std::int64_t clamp_forced(std::int64_t dc) const noexcept {
    const double band = trigger();
    double lim = dc > 0 ? (request_offset_ + band) / ratio_ : (band - request_offset_) / ratio_;
    if (!(lim >= 1.0))
      return 0;
    const double mag = static_cast<double>(dc > 0 ? dc : -dc);
    std::int64_t n = static_cast<std::int64_t>(mag < lim ? mag : lim);
    const std::int64_t room = dc > 0 ? cfg_.coarse_max - coarse_ : coarse_ - cfg_.coarse_min;
    n = n > room ? room : n;
    return dc > 0 ? n : -n;
  }

  constexpr void step(std::int64_t dc) noexcept {
    event_time_ = now_;
    event_dc_ = dc;
    coarse_ += dc;
    o_target_ += ratio_ * static_cast<double>(dc);
    phase_ = phase::post;
    phase_start_ = now_;
    ++steps_;
  }

  constexpr void advance_events() noexcept {
    switch (phase_) {
    case phase::idle: {
      const double off = request_offset_;
      const bool room = off > 0 ? coarse_ < cfg_.coarse_max : coarse_ > cfg_.coarse_min;
      if ((off > trigger() || off < -trigger()) && room)
        start_pre();
      break;
    }
    case phase::pre:
      if (now_ - phase_start_ >= cfg_.window) {
        calibrating_ = forced_dc_ != 0;
        const std::int64_t dc = calibrating_ ? clamp_forced(forced_dc_) : choose_step();
        forced_dc_ = 0;
        if (dc == 0) {
          calibrating_ = false;
          phase_ = phase::idle;
          break;
        }
        pre_.shift((pre_anchor_ - now_) / cfg_.window, 0.0); // into the step's frame
        step(dc);
      }
      break;
    case phase::post:
      if (now_ - phase_start_ >= cfg_.window) {
        fit();
        // A calibration step is one step; a recentring continues toward mid-scale.
        const std::int64_t dc = calibrating_ ? 0 : choose_step();
        calibrating_ = false;
        if (dc == 0) {
          phase_ = phase::idle;
          break;
        }
        // Chained: this step's after-window is the next one's before-window.
        pre_ = post_;
        pre_.shift(-(now_ - event_time_) / cfg_.window, -static_cast<double>(event_dc_));
        post_ = {};
        c_before_ = coarse_;
        step(dc);
      }
      break;
    }
  }

  // The ratio from the windows around the last step, fused with the estimate.
  constexpr void fit() noexcept {
    moments m = pre_;
    m += post_;
    if (m.n < 8 || ratio_var_ == 0.0)
      return; // too few measurements (or none), or the ratio is declared known
    linalg::matrix<3, 3> a{{m.n, m.t, m.v, m.t, m.tt, m.tv, m.v, m.tv, m.vv}};
    linalg::ldlt<3> f;
    if (!f.factor(a)) { // no change of v (or of t) in the windows
      ++rejected_fits_;
      return;
    }
    const linalg::vector<3> rhs{{m.z, m.tz, m.vz}};
    const linalg::vector<3> beta = f.solve(rhs);
    const linalg::vector<3> e2 = f.solve(linalg::vector<3>{{0.0, 0.0, 1.0}});
    double rss = m.zz - linalg::dot(beta, rhs);
    rss = rss > 0.0 ? rss : 0.0;
    const double var_k = rss / (m.n - 3) * e2[2];
    const double r_obs = beta[2] / cfg_.fine_gain;
    double var_obs = var_k / (cfg_.fine_gain * cfg_.fine_gain);
    if (!fmath::isfinite(r_obs) || !(r_obs > 0.0) || !fmath::isfinite(var_obs)) {
      ++rejected_fits_;
      return;
    }
    const double floor = 1e-9 * r_obs; // a noise-free fit is not infinitely certain
    var_obs = var_obs > floor * floor ? var_obs : floor * floor;
    // An error e in fine_gain biases the estimate by e (r - r_used): counted as noise, so
    // the estimate is not more certain than that and keeps converging.
    const double bias = cfg_.fine_gain_uncertainty * (r_obs - ratio_);
    var_obs += bias * bias;
    const double k = ratio_var_ / (ratio_var_ + var_obs);
    ratio_ += k * (r_obs - ratio_);
    ratio_var_ *= 1.0 - k;
    ++fits_;
  }

  two_dac_config cfg_;
  bool ok_;
  sigma_delta<Order> sd_;
  std::int64_t coarse_;
  double c_filt_;         // the coarse code at the pin (filter state)
  double o_target_ = 0.0; // fine-code equivalent of the coarse steps taken (at r_est)
  double o_filt_ = 0.0;   // the same through the coarse filter
  double o_avg_ = 0.0;    // its average over the last interval
  double ratio_, ratio_var_;
  double mid_, half_;
  double request_offset_ = 0.0;
  double now_ = 0.0;
  double dt_ = 0.0; // the current update's interval
  phase phase_ = phase::idle;
  double phase_start_ = 0.0, pre_anchor_ = 0.0, event_time_ = 0.0;
  std::int64_t event_dc_ = 0, forced_dc_ = 0, c_before_ = 0;
  moments pre_{}, post_{};
  double z_ref_ = 0.0;
  bool z_ref_set_ = false;
  bool calibrating_ = false;
  sample sample_{};
  two_dac_codes last_{};
  std::uint64_t steps_ = 0, fits_ = 0, rejected_fits_ = 0, rejected_requests_ = 0,
                rejected_observations_ = 0;
};

} // namespace vtr::servo
