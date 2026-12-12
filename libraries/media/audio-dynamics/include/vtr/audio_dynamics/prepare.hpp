#pragma once
#include <vtr/audio_dynamics/control.hpp>
#include <vtr/filter_design/bands.hpp>

namespace vtr::audio_dynamics {
enum class bypass_mode { track, freeze };
struct config : controller_config {
  double frequency_hz = 120, q = .7;
  bypass_mode bypass = bypass_mode::track;
  friend bool operator==(const config&, const config&) = default;
};
inline bool valid(config c) noexcept {
  return valid(static_cast<controller_config>(c)) && fmath::isfinite(c.frequency_hz) &&
         c.frequency_hz > 0 && fmath::isfinite(c.q) && c.q > 0 &&
         (c.bypass == bypass_mode::track || c.bypass == bypass_mode::freeze);
}
class prepared {
  double rate_;
  config config_;
  signal_filter::section_coefficients band_;
  control_plan control_;
  prepared(double rate, config c, signal_filter::section_coefficients b, control_plan control)
      : rate_(rate), config_(c), band_(b), control_(control) {}
  friend std::expected<prepared, error> prepare(double, config) noexcept;

public:
  double sample_rate() const noexcept { return rate_; }
  const config& settings() const noexcept { return config_; }
  const signal_filter::section_coefficients& coefficients() const noexcept { return band_; }
  const control_plan& control() const noexcept { return control_; }
};
inline std::expected<prepared, error> prepare(double rate, config c = {}) noexcept {
  if (!valid(c))
    return std::unexpected(error::invalid_parameter);
  const auto b = filter_design::normalized_bandpass(rate, c.frequency_hz, c.q);
  if (!b)
    return std::unexpected(error::design);
  const auto control = control_plan::prepare(rate, c);
  if (!control)
    return std::unexpected(control.error());
  return prepared{rate, c, *b, *control};
}
} // namespace vtr::audio_dynamics
