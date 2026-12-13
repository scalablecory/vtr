// Band shapes built on design.hpp: a band-pass for parallel gain weighting, as the
// dynamic band (audio-dynamics) uses it.
#pragma once
#include <vtr/filter_design/design.hpp>

namespace vtr::filter_design {
// Unity-center bandpass with fixed poles. H = 1+(g-1)*B forms a parallel bell.
// The centre is prewarped to `frequency` (Hz, strictly between 0 and rate / 2); q > 0.
// For a fixed g in [0, 1], |1 + (g - 1) B| lies between g and 1 in exact arithmetic;
// rounded coefficients and a moving g need their own checks (this is not a limiter).
// `invalid_parameter` for an argument outside its domain, `unrepresentable` when the
// prewarped frequency or the section does not survive rounding.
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
