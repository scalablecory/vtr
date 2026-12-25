// Integrity of a time source (the GNSS PPS, or the TCXO cross-check), judged by the
// Kalman filter's innovations.
//
// Each measurement's innovation (residual nu, predicted variance S) is classified:
//   outlier   NIS = nu^2 / S above the chi-squared gate: not used; isolated outliers are
//             expected and harmless (multipath, a receiver glitch)
//   step      a persistent shift: consecutive outliers of one sign, or a CUSUM alarm on
//             the standardized innovations (a small bias the gate never sees); the
//             source is quarantined
//   noisy     the NIS window mean above its chi-squared bound: the source is noisier than
//             its model; still used, but flagged (the caller may widen R)
// A quarantined source is watched, not used: once its residuals are stable (a small
// spread around their median over `recover` samples) it is offered back with the offset
// it has settled at (reacquire), so a genuine step (a receiver reset, a moved antenna)
// is accepted deliberately rather than by drifting the clock toward it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/estimation/kalman.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/robust/change.hpp>
#include <vtr/robust/consistency.hpp>

namespace vtr::gpsdo {

enum class source_state : std::uint8_t { healthy, quarantined };
enum class fault : std::uint8_t { none, outlier, step, noisy };

// What happened, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(fault why) noexcept {
  switch (why) {
  case fault::none:
    return "no error";
  case fault::outlier:
    return "one measurement is far from the others";
  case fault::step:
    return "the source has jumped in time, and stays there";
  case fault::noisy:
    return "the source varies more than it should";
  }
  return "unknown error";
}

// The bounds of monitor_config::recover: a line needs three points, and the window of
// residuals a quarantined source keeps holds max_recover.
inline constexpr int min_recover = 3, max_recover = 128;

struct monitor_config {
  double gate_alpha = 1e-4; // per-sample false rejection probability
  double cusum_k = 0.5;     // allowance, standard deviations
  // The CUSUM's alarm threshold. The default calls a good source faulty at most once in 100
  // days at 1 Hz when its errors are independent and no larger than the filter was told;
  // an error that lasts from sample to sample needs bias_allowance (decision 0032).
  double cusum_h = 15.0;
  int step_run = 4; // consecutive same-sign outliers that mean a step
  // Stable samples before a quarantined source returns, min_recover to max_recover
  // (source_monitor::valid); the monitor refuses any other.
  int recover = 60;
  double recover_spread = 3.0; // stable: residual MAD within this many predicted sigmas
  // A bounded bias the measurement may carry that is not a fault (s): a locked
  // oscillator's capture quantization does not average (half a capture count), nor, with
  // no qErr, a hanging receiver sawtooth (half its clock period), nor an error that
  // wanders over many samples (three times its standard deviation). The step detector
  // ignores innovations up to this size (soft threshold before the CUSUM), so a lasting
  // fault that disturbs them by no more goes unseen.
  double bias_allowance = 0.0;
};

struct verdict {
  bool use = false; // feed this measurement to the filter
  fault kind = fault::none;
  source_state state = source_state::healthy;
  bool reacquire = false; // a quarantined source settled: re-align by `offset`
  double offset = 0.0;    // the settled residual (s) when reacquire
  double rate = 0.0;      // the residuals' slope per sample (s) when reacquire: the
                          // prediction's frequency error times the sample interval
};

class source_monitor {
public:
  // `recover` is within its bounds.
  [[nodiscard]] static constexpr bool valid(const monitor_config& config) noexcept {
    return config.recover >= min_recover && config.recover <= max_recover;
  }

  // Panics on a configuration valid() refuses.
  explicit source_monitor(monitor_config c = {}) noexcept
      : c_(c), gate_(robust::nis_gate(1, c.gate_alpha)), cusum_(c.cusum_k, c.cusum_h),
        nis_(1, 1e-3) {
    VTR_ASSERT(valid(c));
  }

  verdict assess(const estimation::innovation& inn) noexcept {
    verdict v;
    const double s = inn.variance > 0 ? inn.variance : 1e-300;
    const double z = inn.residual / fmath::sqrt(s);
    const double n = z * z;
    ++index_;
    if (state_ == source_state::quarantined)
      return watch(inn.residual, fmath::sqrt(s));
    if (n > gate_) {
      const int sign = z > 0 ? 1 : -1;
      run_ = (run_sign_ == sign) ? run_ + 1 : 1;
      run_sign_ = sign;
      v.kind = fault::outlier;
      if (run_ >= c_.step_run) {
        quarantine();
        v.kind = fault::step;
      }
      v.state = state_;
      return v;
    }
    run_ = 0;
    nis_.add(n);
    const double b = c_.bias_allowance / fmath::sqrt(s);
    const double zc = z > b ? z - b : (z < -b ? z + b : 0.0);
    const auto alarm = cusum_.add(zc, index_);
    if (alarm.direction != 0) {
      quarantine();
      v.kind = fault::step;
      v.state = state_;
      return v;
    }
    v.use = true;
    if (nis_.state() == robust::consistency::too_large)
      v.kind = fault::noisy;
    v.state = state_;
    return v;
  }

  // From now on another monitor_config::bias_allowance.
  void allow(double bias) noexcept { c_.bias_allowance = bias; }
  [[nodiscard]] source_state state() const noexcept { return state_; }
  // The caller re-aligned after a reacquire: back to healthy.
  void accept() noexcept {
    state_ = source_state::healthy;
    cusum_.reset(index_ + 1);
    run_ = 0;
  }
  // The prediction this source's residuals are measured against moved (the caller
  // re-aligned another source's states): the residuals watched so far are stale, so a
  // quarantined source starts its recovery window again. No effect when healthy.
  void rewatch() noexcept { count_ = 0; }

private:
  void quarantine() noexcept {
    state_ = source_state::quarantined;
    count_ = 0;
  }
  // Quarantined: collect the residuals of the last `recover` samples. While the source is
  // unused the prediction drifts, so the residuals follow a line, not a level: once their
  // spread about the least-squares line (robust: the MAD) is small, offer the source back
  // at the line's value now. The loop then removes the remaining frequency error from
  // the measurements that follow.
  verdict watch(double residual, double sigma) noexcept {
    verdict v;
    v.kind = fault::step;
    v.state = state_;
    window_[count_ % window_.size()] = residual;
    ++count_;
    const auto need = static_cast<std::size_t>(c_.recover); // within the window (valid)
    if (count_ < need)
      return v;
    // The last `need` samples in arrival order, index 0 the oldest.
    auto at = [&](std::size_t i) { return window_[(count_ - need + i) % window_.size()]; };
    double st = 0, sy = 0, stt = 0, sty = 0;
    for (std::size_t i = 0; i < need; ++i) {
      const double t = static_cast<double>(i), y = at(i);
      st += t;
      sy += y;
      stt += t * t;
      sty += t * y;
    }
    const double n = static_cast<double>(need);
    const double slope = (n * sty - st * sy) / (n * stt - st * st);
    const double icept = (sy - slope * st) / n;
    std::array<double, max_recover> a{};
    for (std::size_t i = 0; i < need; ++i)
      a[i] = fmath::fabs(at(i) - (icept + slope * static_cast<double>(i)));
    sort(a, need);
    const double mad = 1.4826 * a[need / 2];
    if (mad <= c_.recover_spread * sigma) {
      v.reacquire = true;
      v.offset = icept + slope * (n - 1);
      v.rate = slope;
    }
    return v;
  }
  static void sort(std::array<double, max_recover>& a, std::size_t m) noexcept {
    for (std::size_t i = 1; i < m; ++i) {
      const double x = a[i];
      std::size_t j = i;
      while (j > 0 && a[j - 1] > x) {
        a[j] = a[j - 1];
        --j;
      }
      a[j] = x;
    }
  }

  monitor_config c_;
  double gate_;
  robust::cusum cusum_;
  robust::nis_monitor<300> nis_;
  source_state state_ = source_state::healthy;
  std::uint64_t index_ = 0;
  int run_ = 0, run_sign_ = 0;
  std::array<double, max_recover> window_{}; // the last residuals while quarantined
  std::size_t count_ = 0;
};

} // namespace vtr::gpsdo
