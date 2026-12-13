#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <vtr/gain_curve/compression.hpp>
#include <vtr/signal_envelope/envelope.hpp>

namespace vtr::audio_dynamics {
enum class error {
  invalid_parameter,
  design,
  size_overflow,
  storage,
  invalid_groups,
  alias,
  unbound,
  malformed_frame,
  nonfinite_input,
  invalid_state,
  overflow
};
struct fault {
  error code;
  std::size_t channel = 0, group = 0;
};
struct controls {
  double amount = 0, punch_preserve = .75;
  friend bool operator==(const controls&, const controls&) = default;
};
inline bool valid(controls c) noexcept {
  return fmath::isfinite(c.amount) && c.amount >= 0 && c.amount <= 1 &&
         fmath::isfinite(c.punch_preserve) && c.punch_preserve >= 0 && c.punch_preserve <= 1;
}
struct controller_config {
  double amount = 0, punch_preserve = .75;
  gain_curve::compression curve{};
  double fast_seconds = .02, body_seconds = .12;
  double engage_seconds = .03, recover_seconds = .12;
  double relief_rise_seconds = .005, relief_fall_seconds = .03, control_seconds = .01;
  double onset_db = 3, onset_width_db = 6, floor_db = -120;
  friend bool operator==(const controller_config&, const controller_config&) = default;
};
inline bool valid(controller_config c) noexcept {
  const double values[]{c.fast_seconds,        c.body_seconds,
                        c.engage_seconds,      c.recover_seconds,
                        c.relief_rise_seconds, c.relief_fall_seconds,
                        c.control_seconds,     c.onset_db,
                        c.onset_width_db,      c.floor_db};
  for (double x : values)
    if (!fmath::isfinite(x))
      return false;
  return valid(controls{c.amount, c.punch_preserve}) && c.fast_seconds > 0 &&
         c.body_seconds > c.fast_seconds && c.engage_seconds > 0 && c.recover_seconds > 0 &&
         c.relief_rise_seconds > 0 && c.relief_fall_seconds > 0 && c.control_seconds > 0 &&
         c.onset_db >= 0 && c.onset_width_db > 0 && c.floor_db >= -600 && c.floor_db <= 0 &&
         gain_curve::valid(c.curve) && c.curve.range_db <= 120 &&
         fmath::fabs(c.curve.threshold_db) <= 600 && c.curve.knee_db <= 120;
}
class control_plan {
  controller_config config_;
  gain_curve::prepared_compression curve_;
  signal_envelope::smoothing fast_, body_, engage_, recover_, rise_, fall_;
  double floor_;
  std::uint32_t ramp_frames_;
  control_plan(controller_config c, gain_curve::prepared_compression curve,
               signal_envelope::smoothing f, signal_envelope::smoothing b,
               signal_envelope::smoothing a, signal_envelope::smoothing r,
               signal_envelope::smoothing up, signal_envelope::smoothing down, double floor,
               std::uint32_t frames)
      : config_(c), curve_(curve), fast_(f), body_(b), engage_(a), recover_(r), rise_(up),
        fall_(down), floor_(floor), ramp_frames_(frames) {}
  friend struct controller;

public:
  static std::expected<control_plan, error> prepare(double rate,
                                                    controller_config c = {}) noexcept {
    if (!valid(c))
      return std::unexpected(error::invalid_parameter);
    const auto f = signal_envelope::smoothing::prepare(rate, c.fast_seconds),
               b = signal_envelope::smoothing::prepare(rate, c.body_seconds),
               a = signal_envelope::smoothing::prepare(rate, c.engage_seconds),
               r = signal_envelope::smoothing::prepare(rate, c.recover_seconds),
               up = signal_envelope::smoothing::prepare(rate, c.relief_rise_seconds),
               down = signal_envelope::smoothing::prepare(rate, c.relief_fall_seconds);
    const double samples = rate * c.control_seconds;
    if (!f || !b || !a || !r || !up || !down || !fmath::isfinite(samples) || samples <= 0 ||
        samples > std::numeric_limits<std::uint32_t>::max())
      return std::unexpected(error::invalid_parameter);
    auto frames = static_cast<std::uint32_t>(samples);
    if (frames < samples)
      ++frames;
    auto curve = gain_curve::prepared_compression::prepare(c.curve);
    if (!curve)
      return std::unexpected(error::invalid_parameter);
    return control_plan{
        c,     *curve, *f, *b, *a, *r, *up, *down, fmath::exp(c.floor_db * 0.2302585092994045684),
        frames};
  }
  const controller_config& settings() const noexcept { return config_; }
  std::uint32_t ramp_frames() const noexcept { return ramp_frames_; }
};
class control_ramp {
  controls current_{}, target_{};
  std::uint32_t remaining_ = 0;

public:
  std::expected<void, error> reset(controls initial) noexcept {
    if (!valid(initial))
      return std::unexpected(error::invalid_parameter);
    current_ = target_ = initial;
    remaining_ = 0;
    return {};
  }
  std::expected<void, error> retarget(controls target, std::uint32_t frames) noexcept {
    if (!valid(target) || !frames)
      return std::unexpected(error::invalid_parameter);
    if (target == target_)
      return {};
    target_ = target;
    remaining_ = target == current_ ? 0 : frames;
    return {};
  }
  void advance() noexcept {
    if (!remaining_)
      return;
    if (remaining_ == 1)
      current_ = target_;
    else {
      current_.amount += (target_.amount - current_.amount) / remaining_;
      current_.punch_preserve += (target_.punch_preserve - current_.punch_preserve) / remaining_;
    }
    --remaining_;
  }
  controls current() const noexcept { return current_; }
  controls target() const noexcept { return target_; }
  std::uint32_t remaining() const noexcept { return remaining_; }
};
struct group_state {
  signal_envelope::power_state fast{}, body{};
  double sustain_db = 0, relief_db = 0, gain_db = 0;
  friend bool operator==(const group_state&, const group_state&) = default;
};
// Pure mean-power -> next state evaluation; usable without an audio filter.
struct controller {
  static std::expected<group_state, error> evaluate(const control_plan& p, group_state s,
                                                    double power, controls c) noexcept {
    const auto& cfg = p.config_;
    if (!valid(c))
      return std::unexpected(error::invalid_parameter);
    if (!fmath::isfinite(power) || power < 0)
      return std::unexpected(error::invalid_parameter);
    if (!fmath::isfinite(s.sustain_db) || s.sustain_db > 0 || s.sustain_db < -cfg.curve.range_db ||
        !fmath::isfinite(s.relief_db) || s.relief_db < 0 || s.relief_db > cfg.curve.range_db ||
        !fmath::isfinite(s.gain_db) || s.gain_db > 0 || s.gain_db < -cfg.curve.range_db)
      return std::unexpected(error::invalid_state);
    auto f = signal_envelope::evaluate(p.fast_, s.fast, power),
         b = signal_envelope::evaluate(p.body_, s.body, power);
    if (!f || !b)
      return std::unexpected(error::invalid_state);
    s.fast = *f;
    s.body = *b;
    double target = 0, onset = 0;
    if (s.body.value >= p.floor_) {
      const double body_db = fmath::log(s.body.value) * 4.3429448190325182765;
      const double fast_db = fmath::log(std::max(s.fast.value, p.floor_)) * 4.3429448190325182765;
      onset = std::clamp((fast_db - body_db - cfg.onset_db) / cfg.onset_width_db, 0., 1.);
      const auto cut = p.curve_.reduction(body_db);
      if (!cut)
        return std::unexpected(error::overflow);
      target = -*cut;
    }
    const auto sustain = signal_envelope::smooth(target < s.sustain_db ? p.engage_ : p.recover_,
                                                 s.sustain_db, target);
    if (!sustain)
      return std::unexpected(error::overflow);
    s.sustain_db = std::clamp(*sustain, -cfg.curve.range_db, 0.);
    const double relief_target = -s.sustain_db * c.punch_preserve * onset;
    const auto relief = signal_envelope::smooth(relief_target > s.relief_db ? p.rise_ : p.fall_,
                                                s.relief_db, relief_target);
    if (!relief)
      return std::unexpected(error::overflow);
    s.relief_db = std::clamp(*relief, 0., -s.sustain_db);
    s.gain_db = std::clamp(c.amount * (s.sustain_db + s.relief_db), -cfg.curve.range_db, 0.);
    return s;
  }
};
} // namespace vtr::audio_dynamics
