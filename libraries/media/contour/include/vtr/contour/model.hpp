// Contour's filters: three sections in binary64 for a sample rate and two knobs, for a cascade
// of `audio-process` to run. `enhancer.hpp` runs the same three in a chain of `audio`.
//
//   const auto filters = vtr::contour::prepare(48000, {.bass = 0.8});
//
// They are the circuit of Figure 3 of US20090290728A1 (Paul G. Berg, the application of the
// patent behind DigiZoid's SmartVektor), without its output capacitor, and transformed
// bilinearly. The bass knob is one resistance at the input: a larger one lets deeper notes
// through to an amplifier that raises all of the bass, and so the top of the hill grows and
// slides down together. The parts are chosen so that the circuit has the frequency response
// that was measured on one ZO2 2.3 (tests/zo2_measured.inc, within 0.2 dB from 15 Hz to
// 20 kHz); the curves do not say what parts that unit has, nor how it distorts. The treble
// follows the patent's Figure 15, since that unit has no treble knob.
//
// The inverting amplifier's polarity is undone, so that dry and wet add.
#pragma once
#include <algorithm>
#include <array>
#include <expected>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/filter_design/design.hpp>

namespace vtr::contour {
// The two knobs, each from 0 to 1; one beyond its end stands at the end.
struct controls {
  double bass = 0.6;
  double treble = 0;
};
// `invalid_rate`: a rate outside [10000, 192000] or not finite; `invalid_control`: a knob that
// is no number; `unrepresentable`: a section failed to design, which no setting is known to do.
enum class error { invalid_rate, invalid_control, unrepresentable };

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::invalid_rate:
    return "the sample rate is not between 10 kHz and 192 kHz";
  case error::invalid_control:
    return "a knob is not a number";
  case error::unrepresentable:
    return "no filter can be computed for these knobs at this sample rate";
  }
  return "unknown error";
}
namespace detail::circuit {
// The parts, in ohms and farads: standard values near the best fit to the measured curves, for a
// bass potentiometer of 10 kOhm with 32 equal steps (research/projects/smartvektor/zo_fit.py).
inline constexpr double r1 = 20000, r3 = 1600, r4 = 36000, r7 = 100, r10 = 510;
inline constexpr double c1 = 1.5e-6, c3 = 330e-9, c5 = 620e-9;
inline constexpr double one_step = 10000. / 32;
// The treble path: C6 and the resistance are those of the knob at 1, where the rise is the
// strongest of the patent's Figure 15, 4.4 dB at about 17 kHz.
inline constexpr double r6 = 18000, c4 = 1e-9, c6 = 3e-9, least_treble_ohms = 15000;

inline constexpr double middle_hz = 1000;
// Below this place of the bass knob the plain sound is mixed in, the more the lower; above it
// the step is 32 to the power of the knob. So 0.2 is step 2, and 1 step 32.
inline constexpr double plain_below = 0.2;

// a[0] + a[1] s + a[2] s^2, and its power at a squared pitch in radians a second.
using polynomial = std::array<double, 3>;
constexpr double power(const polynomial& a, double w2) noexcept {
  const double real = a[0] - a[2] * w2;
  return real * real + a[1] * a[1] * w2;
}
// Three filters one after the other, `over[i]` over `under[i]`; each is of order 0, 1 or 2.
struct filters {
  std::array<polynomial, 3> over{{{1, 0, 0}, {1, 0, 0}, {1, 0, 0}}}, under = over;

  [[nodiscard]] constexpr double power_at(double w2) const noexcept {
    double all = 1;
    for (std::size_t i = 0; i < over.size(); ++i)
      all *= power(over[i], w2) / power(under[i], w2);
    return all;
  }
};
// The circuit for knobs from 0 to 1; `middle2` is the square of the middle's pitch in radians a
// second, where the plain sound and the circuit's are equally loud before they are mixed. The
// level of the whole is free.
inline std::expected<filters, error> make(controls knobs, double middle2) noexcept {
  filters made;
  double rise = 0, fall = 0; // the time constants of the bass boost: over it and under it
  if (knobs.bass > 0) {
    // 3.46... is the logarithm of 32.
    const double step = fmath::exp(3.4657359027997265 * std::max(knobs.bass, plain_below));
    const double rb = r10 + one_step * step;
    const double first = r7 * c5 + c1 * (rb + r1) + rb * c5;
    const double second = r7 * c5 * c1 * (rb + r1) + rb * c5 * r1 * c1;
    rise = r3 * c3;
    fall = (r3 + r4) * c3;
    made.over[0] = {0, 0, second};
    made.under[0] = {1, first, second};
    const double plain = 1 - knobs.bass / plain_below;
    if (plain > 0.001) {
      // plain * under + wet * over, of the third order, divided by `plain`.
      const double up = fmath::sqrt(power(made.under[0], middle2) * power({1, fall, 0}, middle2) /
                                    (power(made.over[0], middle2) * power({1, rise, 0}, middle2)));
      const double wet = up * (1 - plain) / plain * second;
      const auto mixed = filter_design::factor_cubic(first + fall, second + first * fall + wet,
                                                     second * fall + wet * rise);
      if (!mixed)
        return std::unexpected(error::unrepresentable);
      made.over[0] = {1, mixed->linear, mixed->quadratic};
      rise = mixed->first;
    }
  }
  if (knobs.treble < 0.001) { // about a hundredth of a decibel, at the lowest notes
    made.over[2] = {1, rise, 0};
    made.under[2] = {1, fall, 0};
    return made;
  }
  // The treble path is in the same feedback as the bass boost, whose own time constants are
  // `bass_rise` and `bass_fall`: this divides by what the feedback did without it.
  const double rt = least_treble_ohms / knobs.treble;
  const double bent = r3 * c6 * knobs.treble, bass_rise = r3 * c3, bass_fall = (r3 + r4) * c3;
  const double a = bass_rise + bent, b = (r6 + rt) * c4, c = r4 * c3, e = rt * c4;
  const auto feedback =
      filter_design::factor_cubic(a + b + c, a * b + c * (bent + e), c * bent * e);
  if (!feedback)
    return std::unexpected(error::unrepresentable);
  made.over[1] = {1, a + b, a * b};
  made.under[1] = {1, feedback->linear, feedback->quadratic};
  // The treble's 1 + bass_fall s cancels the one under the bass boost, if there is one.
  made.over[2] = {1, knobs.bass > 0 ? rise : bass_fall, 0};
  made.under[2] = {1, feedback->first + bass_rise, feedback->first * bass_rise};
  return made;
}
constexpr controls at_the_stops(controls knobs) noexcept {
  return {std::clamp(knobs.bass, 0.0, 1.0), std::clamp(knobs.treble, 0.0, 1.0)};
}
} // namespace detail::circuit

// The three filters for `rate` frames a second (fractions allowed) and the knobs, in the order
// in which they run. 1000 Hz stays as loud as it was. With both knobs at 0 they change nothing,
// to the last bit.
inline std::expected<std::array<signal_filter::section_coefficients, 3>, error>
prepare(double rate, controls knobs = {}) noexcept {
  namespace circuit = detail::circuit;
  if (!fmath::isfinite(rate) || rate < 10000 || rate > 192000)
    return std::unexpected(error::invalid_rate);
  if (knobs.bass != knobs.bass || knobs.treble != knobs.treble)
    return std::unexpected(error::invalid_control);
  // The bilinear transform gives a pitch what the circuit gives to this higher one.
  const double half = fmath::pi * (circuit::middle_hz / rate);
  const double middle = 2 * rate * fmath::sin(half) / fmath::cos(half);
  const auto analog = circuit::make(circuit::at_the_stops(knobs), middle * middle);
  if (!analog)
    return std::unexpected(analog.error());
  std::array<signal_filter::section_coefficients, 3> made{};
  for (std::size_t i = 0; i < made.size(); ++i) {
    const auto &over = analog->over[i], &under = analog->under[i];
    if (over == under)
      continue; // it changes nothing, as `made` has it
    const auto one = filter_design::bilinear(over, under, rate, over[2] == 0 && under[2] == 0);
    if (!one)
      return std::unexpected(error::unrepresentable);
    made[i] = *one;
  }
  if (const double level = analog->power_at(middle * middle); level != 1) {
    const double up = 1 / fmath::sqrt(level);
    for (double* one : {&made[0].b0, &made[0].b1, &made[0].b2})
      *one *= up;
  }
  return made;
}
} // namespace vtr::contour
