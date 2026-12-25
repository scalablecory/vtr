// The control half of the dynamic band: a feedforward controller that turns one group's
// mean band power into a smoothed gain in dB, usable without any audio filter.
//
// Per frame, `controller::evaluate` updates a fast and a slower ("body") power estimate,
// takes a soft-knee sustained cut from the body level (`gain_curve::compression`),
// smooths it (engage when deepening, recover when releasing), and adds back an onset
// relief that grows with the fast-over-body level (`onset_db` over `onset_width_db`),
// scaled by `punch_preserve` and never exceeding the current cut. The dynamic gain is
// `amount` times (cut + relief), so it stays in [-range_db, 0]: the band is only ever
// reduced, never boosted. `control_ramp` moves `amount` and `punch_preserve` linearly
// over the plan's `ramp_frames()`.
//
// Pure and synchronous: no allocation, no global state. Errors are `error` values; a
// state outside its domain is refused (`invalid_state`), not repaired.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <vtr/gain_curve/compression.hpp>
#include <vtr/signal_envelope/envelope.hpp>

namespace vtr::audio_dynamics {
// Why a preparation, bind or frame was refused. `design`: the band filter could not be
// designed at this rate; `storage`: a workspace span is short; `invalid_groups`: the
// channel-to-group map is malformed; `malformed_frame`: a frame's size is not the bound
// channel count; `invalid_state`: a history or controller state is outside its domain;
// `overflow`: arithmetic left the finite range.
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

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::invalid_parameter:
    return "a setting is out of its range";
  case error::design:
    return "no such band at this sample rate";
  case error::size_overflow:
    return "too many channels or groups";
  case error::storage:
    return "the memory given for the band is too small";
  case error::invalid_groups:
    return "the list of which channels go together is wrong";
  case error::alias:
    return "two pieces of the memory given for the band overlap";
  case error::unbound:
    return "the band is not set up yet";
  case error::malformed_frame:
    return "a frame has not one sample for each channel";
  case error::nonfinite_input:
    return "a sample is infinite, or not a number";
  case error::invalid_state:
    return "what the band remembers of the sound is damaged: reset it";
  case error::overflow:
    return "the sound has grown out of all bounds";
  }
  return "unknown error";
}
// A refusal and where it happened: the channel and link group concerned (0 when the
// failure is not tied to one).
struct fault {
  error code;
  std::size_t channel = 0, group = 0;
};
// The live controls, each in [0, 1]: `amount` scales the dynamic gain (0 leaves the band
// untouched), `punch_preserve` the share of the cut given back on onsets.
struct controls {
  double amount = 0, punch_preserve = .75;
  friend bool operator==(const controls&, const controls&) = default;
};
// True when both controls are finite and in [0, 1].
inline bool valid(controls c) noexcept {
  return fmath::isfinite(c.amount) && c.amount >= 0 && c.amount <= 1 &&
         fmath::isfinite(c.punch_preserve) && c.punch_preserve >= 0 && c.punch_preserve <= 1;
}
// The rate-independent controller settings. `amount` and `punch_preserve` are the
// initial `controls`. `curve` gives the sustained cut from the body level in dB.
// Smoothing time constants in seconds: `fast_seconds` and `body_seconds` for the two
// power estimates (body slower than fast), `engage_seconds` while the cut deepens and
// `recover_seconds` while it releases, `relief_rise_seconds` and `relief_fall_seconds`
// for the onset relief; `control_seconds` is the ramp time of a control change. Onset:
// relief starts when fast exceeds body by `onset_db` and is full `onset_width_db` above
// that. Below `floor_db` (body power, in dB) no cut is taken.
struct controller_config {
  double amount = 0, punch_preserve = .75;
  gain_curve::compression curve{};
  double fast_seconds = .02, body_seconds = .12;
  double engage_seconds = .03, recover_seconds = .12;
  double relief_rise_seconds = .005, relief_fall_seconds = .03, control_seconds = .01;
  double onset_db = 3, onset_width_db = 6, floor_db = -120;
  friend bool operator==(const controller_config&, const controller_config&) = default;
};
// True when every field is finite and in its domain: valid controls, positive times with
// body slower than fast, onset_db >= 0, onset_width_db > 0, floor_db in [-600, 0], a
// valid curve with range and knee at most 120 dB and |threshold| at most 600 dB.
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
// A controller configuration prepared for one sample rate: the smoothing coefficients,
// the prepared curve, the linear power floor and the ramp length in frames. Immutable;
// made only by `prepare`.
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
  // Prepares `c` at `rate` frames per second. `invalid_parameter` when `c` is not valid,
  // a smoothing or the curve cannot be prepared, or `control_seconds` at this rate is
  // not between 0 and 2^32 - 1 frames (rounded up to whole frames).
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
// A linear ramp of the live controls toward a target, one step per `advance`.
class control_ramp {
  // The controls in effect and the ones being approached; equal when idle.
  controls current_{}, target_{};
  // Frames left until `current_` reaches `target_`; 0 when idle.
  std::uint32_t remaining_ = 0;

public:
  // Jumps to `initial` with no ramp; `invalid_parameter` (and no change) if it is invalid.
  std::expected<void, error> reset(controls initial) noexcept {
    if (!valid(initial))
      return std::unexpected(error::invalid_parameter);
    current_ = target_ = initial;
    remaining_ = 0;
    return {};
  }
  // Starts a ramp from the current controls to `target` over `frames` advances. The same
  // target as now is a no-op (a running ramp continues); a target equal to the current
  // controls stops the ramp. `invalid_parameter` for an invalid target or zero frames.
  std::expected<void, error> retarget(controls target, std::uint32_t frames) noexcept {
    if (!valid(target) || !frames)
      return std::unexpected(error::invalid_parameter);
    if (target == target_)
      return {};
    target_ = target;
    remaining_ = target == current_ ? 0 : frames;
    return {};
  }
  // One frame of the ramp: moves the current controls 1/remaining of the way, landing
  // exactly on the target at the last step. Nothing when idle.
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
// One link group's controller history, carried from frame to frame by the caller (or the
// processor's workspace). `fast` and `body`: the two mean-power estimates;
// `sustain_db`: the smoothed cut, in [-range_db, 0]; `relief_db`: the onset relief, in
// [0, -sustain_db]; `gain_db`: the dynamic gain applied, in [-range_db, 0].
// Value-initialized is the silent, unity-gain state.
struct group_state {
  signal_envelope::power_state fast{}, body{};
  double sustain_db = 0, relief_db = 0, gain_db = 0;
  friend bool operator==(const group_state&, const group_state&) = default;
};
// Pure mean-power -> next state evaluation; usable without an audio filter.
struct controller {
  // The state after one frame of mean power `power` (>= 0, linear) under `c`, as the
  // header comment describes; `s` is not modified. `invalid_parameter` for invalid
  // controls or power; `invalid_state` when `s` is outside the ranges `group_state`
  // states; `overflow` when the arithmetic leaves the finite range.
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
