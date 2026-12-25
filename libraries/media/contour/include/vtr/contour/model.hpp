// Contour's static model: the four binary64 sections of the reference enhancement
// filter at a sample rate and knob setting, for an `audio_process` cascade to run.
//
// The sections are the bilinear transforms of the derived transfer of the ideal
// Figure-3 topology with its load (order 2 + 2 + 1 + 1: input network, feedback
// shaping, shelving, output coupling), each stable on its own, with the inverting
// stage's polarity compensated so dry/wet mixing adds rather than cancels. The
// component values are the research's hypothetical bill of materials
// (research/projects/smartvektor/), not measured or recovered values; no nonlinearity
// or hardware fidelity is claimed. No dynamics: that is dynamics.hpp, opt-in.
#pragma once
#include <array>
#include <expected>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/filter_design/design.hpp>

namespace vtr::contour {
// Contour's initial reference is inspired by DigiZoid SmartVektor / Paul Berg.
// Explicitly hypothetical Figure-3 values, not recovered ZO component values.
// Knobs map continuously to 100..100000 ohms; center matches the research fixture.
// Each knob is in [0, 1], mapped linearly onto its rheostat (in series with a fixed
// 100 ohms); the default matches the fixture's 10 kOhm.
struct controls {
  double bass = 9900. / 99900., treble = 9900. / 99900.;
};
// `invalid_rate`: a rate outside [10000, 192000] or not finite; `invalid_control`: a
// knob outside [0, 1]; `unrepresentable`: a factor or section failed to design.
enum class error { invalid_rate, invalid_control, unrepresentable };

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::invalid_rate:
    return "the sample rate is not between 10 kHz and 192 kHz";
  case error::invalid_control:
    return "a knob is not between 0 and 1";
  case error::unrepresentable:
    return "no filter can be computed for these knobs at this sample rate";
  }
  return "unknown error";
}
namespace detail::circuit {
// The assumed parts of Figure 3, in ohms and farads; `load` in seconds.
inline constexpr double r1 = 10000, r3 = 1000, r4 = 100000, r6 = 10000, r7 = 100;
inline constexpr double c1 = 1e-6, c2 = 100e-6, c3 = 1e-6, c4 = 1e-9, c5 = 1e-6, c6 = 100e-12;
inline constexpr double load = 32 * c2;
} // namespace detail::circuit

// The four sections for `rate` frames per second (fractional rates allowed) and
// `knobs`, in processing order.
inline std::expected<std::array<signal_filter::section_coefficients, 4>, error>
prepare(double rate, controls knobs = {}) noexcept {
  if (!fmath::isfinite(rate) || rate < 10000 || rate > 192000)
    return std::unexpected(error::invalid_rate);
  if (!fmath::isfinite(knobs.bass) || !fmath::isfinite(knobs.treble) || knobs.bass < 0 ||
      knobs.bass > 1 || knobs.treble < 0 || knobs.treble > 1)
    return std::unexpected(error::invalid_control);
  const double rb = 200 + 99900 * knobs.bass, rt = 200 + 99900 * knobs.treble;
  using namespace detail::circuit; // `detail::levels` (enhancer.hpp) has the same formulas
  const double a = r3 * (c3 + c6), b = (r6 + rt) * c4, c = r4 * c3, d = r3 * c6, e = rt * c4;
  const auto feedback = filter_design::factor_cubic(a + b + c, a * b + c * (d + e), c * d * e);
  if (!feedback)
    return std::unexpected(error::unrepresentable);
  const double source1 = r7 * c5 + c1 * (rb + r1) + rb * c5;
  const double source2 = r7 * c5 * c1 * (rb + r1) + rb * c5 * r1 * c1;
  // Compensate the ideal inverting op-amp's global polarity before dry/wet mix.
  const auto front = filter_design::bilinear({0, rb * c5, 0}, {1, source1, source2}, rate);
  const auto shaping = filter_design::bilinear({0, r4 * c1, r4 * c1 * a},
                                               {1, feedback->linear, feedback->quadratic}, rate);
  const auto shelving = filter_design::bilinear({1, b, 0}, {1, feedback->first, 0}, rate, true);
  const auto coupling = filter_design::bilinear({0, load, 0}, {1, load, 0}, rate, true);
  if (!front || !shaping || !shelving || !coupling)
    return std::unexpected(error::unrepresentable);
  return std::array{*front, *shaping, *shelving, *coupling};
}
} // namespace vtr::contour
