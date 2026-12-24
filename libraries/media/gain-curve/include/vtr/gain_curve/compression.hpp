// A memoryless downward-compression gain curve in dB, and dB to linear conversion.
//
// With d = level - threshold and slope = 1 - 1/ratio, the reduction is 0 for
// d <= -knee/2, slope * d above +knee/2, and the quadratic slope * (d + knee/2)^2 /
// (2 knee) between (joining the two with matching value and slope), always capped at
// `range_db`. Pure functions on finite doubles: no state, no allocation.
#pragma once
#include <algorithm>
#include <expected>
#include <vtr/fmath/fmath.hpp>

namespace vtr::gain_curve {
// `invalid_parameter`: a curve setting outside its domain; `invalid_input`: a
// non-finite level or a positive gain; `unrepresentable`: a result outside the finite
// range.
enum class error { invalid_parameter, invalid_input, unrepresentable };

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::invalid_parameter:
    return "a setting of the curve is out of its range";
  case error::invalid_input:
    return "the level is infinite or not a number, or the gain is above 0 dB";
  case error::unrepresentable:
    return "the curve gives a gain too large or too small to compute";
  }
  return "unknown error";
}
// The curve: `threshold_db` (finite), `ratio` (>= 1; 1 means no compression),
// `knee_db` (>= 0, the width of the soft knee centred on the threshold; 0 is a hard
// knee) and `range_db` (>= 0, the most reduction ever applied).
struct compression {
  double threshold_db = -24, ratio = 3, knee_db = 6, range_db = 6;
  friend bool operator==(const compression&, const compression&) = default;
};
// True when every field is finite and in the domain `compression` states (a knee too
// small to halve is refused).
inline bool valid(compression c) noexcept {
  return fmath::isfinite(c.threshold_db) && fmath::isfinite(c.ratio) && c.ratio >= 1 &&
         fmath::isfinite(c.knee_db) && c.knee_db >= 0 && fmath::isfinite(c.range_db) &&
         c.range_db >= 0 && (c.knee_db == 0 || c.knee_db * .5 > 0);
}
// Validated immutable transfer. Constant ratio/knee work belongs to preparation.
class prepared_compression {
  compression c_;
  // 1 - 1/ratio and knee_db / 2, computed once.
  double slope_, half_;
  prepared_compression(compression c, double slope, double half)
      : c_(c), slope_(slope), half_(half) {}

public:
  // `invalid_parameter` when `c` is not valid.
  static std::expected<prepared_compression, error> prepare(compression c) noexcept {
    if (!valid(c))
      return std::unexpected(error::invalid_parameter);
    const double slope = 1 - 1 / c.ratio;
    return prepared_compression{c, slope, c.knee_db * .5};
  }
  compression settings() const noexcept { return c_; }
  // Positive attenuation in dB; the caller supplies a finite level.
  // The curve at the top of this file, in [0, range_db]; 0 for ratio 1 or range 0.
  // `invalid_input` for a non-finite level, `unrepresentable` when level - threshold
  // overflows.
  std::expected<double, error> reduction(double level_db) const noexcept {
    if (!fmath::isfinite(level_db))
      return std::unexpected(error::invalid_input);
    const auto c = c_;
    if (c.ratio == 1 || c.range_db == 0)
      return 0.;
    const double d = level_db - c.threshold_db, half = half_;
    if (!fmath::isfinite(d))
      return std::unexpected(error::unrepresentable);
    if (d <= -half)
      return 0.;
    const double slope = slope_;
    if (c.knee_db == 0 || d >= half)
      return std::min(c.range_db, slope * d);
    const double t = d / c.knee_db + .5;
    return std::min(c.range_db, (slope * half) * t * t);
  }
};
// One-shot form: prepares `c` (its errors) and returns the reduction at `level_db`.
inline std::expected<double, error> reduction(compression c, double level_db) noexcept {
  const auto p = prepared_compression::prepare(c);
  if (!p)
    return std::unexpected(p.error());
  return p->reduction(level_db);
}
// Nonpositive values describe attenuation. Zero underflow is an explicit valid result.
// 10^(db / 20) in [0, 1] for finite db <= 0; `invalid_input` otherwise.
inline std::expected<double, error> linear(double db) noexcept {
  if (!fmath::isfinite(db) || db > 0)
    return std::unexpected(error::invalid_input);
  const double result = fmath::exp(db * 0.1151292546497022842);
  if (!fmath::isfinite(result))
    return std::unexpected(error::unrepresentable);
  return result;
}
} // namespace vtr::gain_curve
