#pragma once
#include <expected>
#include <limits>
#include <vtr/fmath/fmath.hpp>

namespace vtr::signal_envelope {
enum class error { invalid_parameter, unrepresentable, invalid_state, invalid_input, overflow };
// A time constant reaches 1-1/e of a step. Stored as the small update fraction.
class smoothing {
  double step_;
  explicit constexpr smoothing(double s) : step_(s) {}

public:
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
struct power_state {
  double value = 0;
  friend bool operator==(const power_state&, const power_state&) = default;
};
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
