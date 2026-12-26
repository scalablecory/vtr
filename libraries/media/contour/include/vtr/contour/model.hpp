// Contour's filters: three sections in binary64 for a sample rate and two knobs, for a cascade
// of `audio-process` to run. `enhancer.hpp` runs the same three in a chain of `audio`.
//
//   const auto filters = vtr::contour::prepare(48000, {.bass = 0.8});
//
// The bass is the circuit of Figure 3 of US20090290728A1 (Paul G. Berg, the application of the
// patent behind DigiZoid's SmartVektor), without its output capacitor, and transformed
// bilinearly. The bass knob is one resistance at the input: a larger one lets deeper notes
// through to an amplifier that raises all of the bass, and so the top of the hill grows and
// slides down together. The parts are chosen so that the circuit has the frequency response
// that was measured on one ZO2 2.3 (tests/zo2_measured.inc, within 0.2 dB from 15 Hz to
// 20 kHz); the curves do not say what parts that unit has, nor how it distorts. The inverting
// amplifier's polarity is undone, so that dry and wet add.
//
// The treble is a hill of our own design, as high as the bass: that unit has no treble knob. From
// the patent it has that the top goes higher in pitch as it grows, from 7 to 17 kHz.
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

inline constexpr double middle_hz = 1000;
// The treble's hill. Its top goes from `treble_from_hz` to e^0.887 times that, 17 kHz, or stands
// at `treble_most_of_rate` of the sample rate if that is lower. The knob at 1 gives e^1.7385
// times the sound, 15.1 dB: 14.9 against the middle, of which the hill's foot has 0.2.
inline constexpr double treble_from_hz = 7000, treble_slide = 0.8873031950009027,
                        treble_rise = 1.7384517452105046, treble_most_of_rate = 0.4;
// How wide the hill is: wider would be heard more, and would move the bass against the middle.
inline constexpr double treble_width = 0.62;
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
// A pitch in radians a second; for a sample rate the higher one whose response the bilinear
// transform gives to `hz`. A rate of 0 means none.
inline double radians(double hz, double rate) noexcept {
  if (rate == 0)
    return 2 * fmath::pi * hz;
  const double half = fmath::pi * (hz / rate);
  return 2 * rate * fmath::sin(half) / fmath::cos(half);
}
// The filters for knobs from 0 to 1, to be transformed for `rate`, or as they are for a rate
// of 0. The level of the whole is free. The plain sound and the circuit's are equally loud in
// the middle before they are mixed.
inline std::expected<filters, error> make(controls knobs, double rate) noexcept {
  filters made;
  if (knobs.treble > 0) {
    // At the top the numerator's middle term is all there is, so the top has its height at each
    // rate. That term is the true pitch's, so the hill's foot is as wide at each rate too.
    const double wanted = treble_from_hz * fmath::exp(treble_slide * knobs.treble);
    const double top =
        radians(rate == 0 ? wanted : std::min(wanted, treble_most_of_rate * rate), rate);
    const double wide = treble_width / radians(wanted, 0);
    made.over[1] = {1, fmath::exp(treble_rise * knobs.treble) * wide, 1 / (top * top)};
    made.under[1] = {1, wide, 1 / (top * top)};
  }
  if (!(knobs.bass > 0))
    return made;
  // 3.46... is the logarithm of 32.
  const double step = fmath::exp(3.4657359027997265 * std::max(knobs.bass, plain_below));
  const double rb = r10 + one_step * step;
  const double first = r7 * c5 + c1 * (rb + r1) + rb * c5;
  const double second = r7 * c5 * c1 * (rb + r1) + rb * c5 * r1 * c1;
  const double rise = r3 * c3, fall = (r3 + r4) * c3; // the time constants of the bass boost
  made.over[0] = {0, 0, second};
  made.under[0] = {1, first, second};
  made.over[2] = {1, rise, 0};
  made.under[2] = {1, fall, 0};
  const double plain = 1 - knobs.bass / plain_below;
  if (plain > 0.001) {
    // plain * under + wet * over, of the third order, divided by `plain`.
    const double middle = radians(middle_hz, rate), middle2 = middle * middle;
    const double up = fmath::sqrt(power(made.under[0], middle2) * power(made.under[2], middle2) /
                                  (power(made.over[0], middle2) * power(made.over[2], middle2)));
    const double wet = up * (1 - plain) / plain * second;
    const auto mixed = filter_design::factor_cubic(first + fall, second + first * fall + wet,
                                                   second * fall + wet * rise);
    if (!mixed)
      return std::unexpected(error::unrepresentable);
    made.over[0] = {1, mixed->linear, mixed->quadratic};
    made.over[2] = {1, mixed->first, 0};
  }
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
  const double middle = circuit::radians(circuit::middle_hz, rate);
  const auto analog = circuit::make(circuit::at_the_stops(knobs), rate);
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
