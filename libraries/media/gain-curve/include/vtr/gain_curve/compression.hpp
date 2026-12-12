#pragma once
#include <algorithm>
#include <expected>
#include <vtr/fmath/fmath.hpp>

namespace vtr::gain_curve {
enum class error { invalid_parameter, invalid_input, unrepresentable };
struct compression {
  double threshold_db = -24, ratio = 3, knee_db = 6, range_db = 6;
};
inline bool valid(compression c) noexcept {
  return fmath::isfinite(c.threshold_db) && fmath::isfinite(c.ratio) && c.ratio >= 1 &&
         fmath::isfinite(c.knee_db) && c.knee_db >= 0 && fmath::isfinite(c.range_db) &&
         c.range_db >= 0 && (c.knee_db == 0 || c.knee_db * .5 > 0);
}
// Positive attenuation in dB. A quadratic soft knee joins zero and linear reduction.
inline std::expected<double, error> reduction(compression c, double level_db) noexcept {
  if (!valid(c))
    return std::unexpected(error::invalid_parameter);
  if (!fmath::isfinite(level_db))
    return std::unexpected(error::invalid_input);
  if (c.ratio == 1 || c.range_db == 0)
    return 0.;
  const double d = level_db - c.threshold_db, half = c.knee_db * .5;
  if (!fmath::isfinite(d))
    return std::unexpected(error::unrepresentable);
  if (d <= -half)
    return 0.;
  const double slope = 1 - 1 / c.ratio;
  if (c.knee_db == 0 || d >= half)
    return std::min(c.range_db, slope * d);
  const double t = d / c.knee_db + .5;
  return std::min(c.range_db, (slope * half) * t * t);
}
// Nonpositive values describe attenuation. Zero underflow is an explicit valid result.
inline std::expected<double, error> linear(double db) noexcept {
  if (!fmath::isfinite(db) || db > 0)
    return std::unexpected(error::invalid_input);
  const double result = fmath::exp(db * 0.1151292546497022842);
  if (!fmath::isfinite(result))
    return std::unexpected(error::unrepresentable);
  return result;
}
} // namespace vtr::gain_curve
