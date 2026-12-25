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

  // Where to begin, by what is to be caught: `amount` is 1, and each field can be changed. The
  // levels are for a finished mix, and first proposals. `audio::holding` has the same two.
  //
  // A bass line in which the note at `hz` is louder than the rest: each note by itself.
  static constexpr config bass_notes(double hz) noexcept {
    config made;
    made.amount = 1;
    made.curve = {.threshold_db = -24, .ratio = 10, .knee_db = 6, .range_db = 18};
    made.fast_seconds = .01;
    made.body_seconds = .03;
    made.engage_seconds = .005;
    made.recover_seconds = .05;
    made.frequency_hz = hz;
    made.q = 1.5;
    return made;
  }
  // The hiss of an "s": within a few milliseconds, and nothing is let through.
  static constexpr config hiss(double hz = 6000) noexcept {
    config made;
    made.amount = 1;
    made.punch_preserve = 0;
    made.curve = {.threshold_db = -33, .ratio = 4, .knee_db = 6, .range_db = 12};
    made.fast_seconds = .002;
    made.body_seconds = .006;
    made.engage_seconds = .002;
    made.recover_seconds = .04;
    made.frequency_hz = hz;
    made.q = 1;
    return made;
  }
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
