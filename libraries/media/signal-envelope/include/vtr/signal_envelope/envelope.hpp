// One-pole smoothing of a signed value and of a nonnegative power estimate, per sample:
// next = previous + step (target - previous), with step from a time constant.
//
// Pure functions: the caller owns every state and coefficient (reset a power estimate
// with `power_state{}`), nothing is retained, nothing allocates. A non-finite or
// out-of-domain state is refused, never repaired.
#pragma once
#include <cstdint>
#include <expected>
#include <limits>
#include <vtr/fmath/fmath.hpp>

namespace vtr::signal_envelope {
// `invalid_parameter`: a rate or time outside its domain; `unrepresentable`: the update
// fraction rounds to 0 or to no change; `invalid_state`: the previous value is not
// finite (or a power is negative); `invalid_input`: the target is not finite (or a power
// is negative); `overflow`: the update left the finite range.
enum class error : std::uint8_t {
  invalid_parameter,
  unrepresentable,
  invalid_state,
  invalid_input,
  overflow
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::invalid_parameter:
    return "a time or the sample rate is out of its range";
  case error::unrepresentable:
    return "the time is too long for this sample rate: the envelope would never move";
  case error::invalid_state:
    return "the value before is not a level";
  case error::invalid_input:
    return "the new value is not a level";
  case error::overflow:
    return "the level has grown out of all bounds";
  }
  return "unknown error";
}
// A time constant reaches 1-1/e of a step. Stored as the small update fraction.
class smoothing {
  // The per-sample update fraction, in (0, 1]: -expm1(-1 / (rate * seconds)).
  double step_;
  explicit constexpr smoothing(double s) : step_(s) {}

public:
  // A time constant of `seconds` at `rate` samples per second, both finite and
  // positive (`invalid_parameter` otherwise). A product too small to invert gives an
  // instantaneous step of 1; a product of 0, or a step that would leave a value
  // unchanged, is `unrepresentable`.
  static std::expected<smoothing, error> prepare(double rate, double seconds) noexcept {
    if (!fmath::isfinite(rate) || !fmath::isfinite(seconds) || rate <= 0 || seconds <= 0)
      return std::unexpected(error::invalid_parameter);
    const double samples = rate * seconds;
    if (!fmath::isfinite(samples) || samples == 0)
      return std::unexpected(error::unrepresentable);
    if (samples <= 1 / std::numeric_limits<double>::max())
      return smoothing{1};
    const double s = -fmath::expm1(-1 / samples);
    if (!(s > 0 && s <= 1) || 1 - s == 1)
      return std::unexpected(error::unrepresentable);
    return smoothing{s};
  }
  double step() const noexcept { return step_; }
};
// One step from `previous` toward `target`; exactly `target` when they are equal or the
// step is 1. `invalid_state` for a non-finite previous, `invalid_input` for a
// non-finite target, `overflow` when the result is not finite.
inline std::expected<double, error> smooth(smoothing c, double previous, double target) noexcept {
  if (!fmath::isfinite(previous))
    return std::unexpected(error::invalid_state);
  if (!fmath::isfinite(target))
    return std::unexpected(error::invalid_input);
  if (previous == target || c.step() == 1)
    return target;
  const double next = (1 - c.step()) * previous + c.step() * target;
  if (!fmath::isfinite(next))
    return std::unexpected(error::overflow);
  return next;
}
// A smoothed mean power (linear, >= 0), carried by the caller from sample to sample.
struct power_state {
  double value = 0;
  friend bool operator==(const power_state&, const power_state&) = default;
};
// The state after one sample of `power` (finite, >= 0); `s` is not modified.
// `invalid_state` for a negative or non-finite state, `invalid_input` for such a power,
// and `smooth`'s errors.
inline std::expected<power_state, error> evaluate(smoothing c, power_state s,
                                                  double power) noexcept {
  if (!fmath::isfinite(s.value) || s.value < 0)
    return std::unexpected(error::invalid_state);
  if (!fmath::isfinite(power) || power < 0)
    return std::unexpected(error::invalid_input);
  const auto next = smooth(c, s.value, power);
  if (!next)
    return std::unexpected(next.error());
  return power_state{*next};
}
} // namespace vtr::signal_envelope
