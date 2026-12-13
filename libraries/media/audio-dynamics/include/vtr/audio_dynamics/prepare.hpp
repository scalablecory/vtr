// Preparation of a dynamic band: the band's configuration checked and turned, for one
// sample rate, into an immutable `prepared` plan (the band-pass section and the
// controller plan). The plan is what `processor::bind` borrows; preparing allocates
// nothing and has no state.
#pragma once
#include <vtr/audio_dynamics/control.hpp>
#include <vtr/filter_design/bands.hpp>

namespace vtr::audio_dynamics {
// What the processor does with its controller while `amount` is 0: `track` keeps the
// estimates running, `freeze` skips the band and controller work (gains held at 0 dB).
enum class bypass_mode { track, freeze };
// A band's whole configuration: the controller settings plus the band's centre
// `frequency_hz` and `q` (normalized fixed-pole band-pass) and the bypass policy.
struct config : controller_config {
  double frequency_hz = 120, q = .7;
  bypass_mode bypass = bypass_mode::track;
  friend bool operator==(const config&, const config&) = default;
};
// True for a valid controller configuration with finite positive frequency and q and a
// known bypass mode; the rate-dependent checks are `prepare`'s.
inline bool valid(config c) noexcept {
  return valid(static_cast<controller_config>(c)) && fmath::isfinite(c.frequency_hz) &&
         c.frequency_hz > 0 && fmath::isfinite(c.q) && c.q > 0 &&
         (c.bypass == bypass_mode::track || c.bypass == bypass_mode::freeze);
}
// An immutable band plan for one rate, made only by `prepare`. A processor bound to it
// borrows it: it must outlive the binding.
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
// Prepares `c` at `rate` frames per second. `invalid_parameter` when `c` is not valid or
// the controller cannot be prepared at this rate; `design` when the band-pass cannot be
// designed (for example a centre frequency at or above Nyquist).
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
