#pragma once
#include <vtr/filter_design/design.hpp>

namespace vtr::filter_design {
// Unity-center bandpass with fixed poles. H = 1+(g-1)*B forms a parallel bell.
inline std::expected<section, error> normalized_bandpass(double rate, double frequency,
                                                         double q) noexcept {
  if (!fmath::isfinite(rate) || !fmath::isfinite(frequency) || !fmath::isfinite(q) ||
      !(rate > 0 && frequency > 0 && frequency < rate * .5 && q > 0))
    return std::unexpected(error::invalid_parameter);
  const double theta = fmath::pi * (frequency / rate);
  const double omega = 2 * rate * (fmath::sin(theta) / fmath::cos(theta));
  if (!fmath::isfinite(omega) || !(omega > 0))
    return std::unexpected(error::unrepresentable);
  return bilinear({0, omega / q, 0}, {omega * omega, omega / q, 1}, rate);
}
} // namespace vtr::filter_design
