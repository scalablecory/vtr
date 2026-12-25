// Learns what a setting does to a clock's rate, and says which setting gives a wanted one
// (decision 0249): the DAC that tunes an oscillator, whose data sheet says "about 1 ppm".
//
//   servo::knob knob({.lowest = 0, .highest = 65535, .pull = per_million(1)});
//   knob.learn(20'000, fast(per_billion(300))); // measured at this setting
//   set_dac(knob.code_for(slow(per_billion(50))));
//
// It is efc_model (actuator.hpp) that believes its data sheet until it has measured better:
// a first measurement moves the level and leaves the pull nearly alone. It may be told one
// setting for months. That says something about the level, which it follows as the part
// ages, and nothing about the pull, which it keeps.
#pragma once

#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/servo/actuator.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::servo {

// What a knob is told.
struct knob_config {
  timebase::required<std::int64_t> lowest, highest; // its settings
  // What it does from the middle to the highest setting, as the data sheet has it. Negative
  // if a higher setting is slower. Half as much, or half as much again, is soon found out.
  timebase::required<timebase::parts> pull;
  // How far one measurement is off, one standard deviation. Left out: a hundredth of the
  // pull.
  timebase::parts noise{};

  // Not a knob that has one setting or does nothing, or a negative noise.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const timebase::parts all = pull;
    return *lowest < *highest && all.finite() && all.fraction() != 0 && noise.finite() &&
           noise.fraction() >= 0;
  }
};

// The learned curve: measured rates in, settings out.
class knob {
public:
  // A configuration that is not valid() stops the program.
  constexpr explicit knob(const knob_config& config) noexcept
      : curve_(config.lowest, config.highest, (*config.pull).fraction(), 0.9999, prior(config)),
        lowest_(config.lowest), highest_(config.highest) {
    VTR_ASSERT(config.valid());
  }

  // Tells it the clock's rate that was measured at a setting, once the setting has had its
  // effect. One between two whole ones is fine (between_steps.hpp makes them). A setting that
  // the knob does not have, or a rate that is no number, is counted and changes nothing.
  constexpr void learn(double setting, timebase::rate measured) noexcept {
    const bool has = setting >= static_cast<double>(lowest_) && //
                     setting <= static_cast<double>(highest_);
    if (has && measured.finite())
      curve_.learn(setting, measured.fast().fraction());
    else
      ++refused_;
  }

  // The whole setting that comes nearest to a rate; the end of the range for one that is
  // beyond it (reaches()).
  [[nodiscard]] constexpr std::int64_t code_for(timebase::rate wanted) const noexcept {
    const double offset = setting_for(wanted) - static_cast<double>(lowest_);
    return lowest_ + static_cast<std::int64_t>(offset + 0.5);
  }
  // The same with its fraction, for between_steps.
  [[nodiscard]] constexpr double setting_for(timebase::rate wanted) const noexcept {
    return wanted.finite() ? curve_.inverse(wanted.fast().fraction())
                           : curve_.inverse(0); // as if none were wanted
  }
  // Whether the range has it.
  [[nodiscard]] constexpr bool reaches(timebase::rate wanted) const noexcept {
    const double rate = wanted.fast().fraction();
    const double one = curve_.frequency(static_cast<double>(lowest_));
    const double other = curve_.frequency(static_cast<double>(highest_));
    return one < other ? one <= rate && rate <= other : other <= rate && rate <= one;
  }
  // What it expects at a setting.
  [[nodiscard]] constexpr timebase::rate rate_at(double setting) const noexcept {
    return timebase::fast(timebase::parts::from_fraction(curve_.frequency(setting)));
  }
  // The measurements that it did not take.
  [[nodiscard]] constexpr std::uint64_t refused() const noexcept { return refused_; }

private:
  // How far the data sheet may be wrong, in variances of one measurement: the level by the
  // whole pull, the pull by half, and a tenth of it for the bend. A noise below a thousandth
  // of the pull counts as one: beyond that the sums run out of digits.
  static constexpr efc_prior prior(const knob_config& config) noexcept {
    const double pull = fmath::fabs((*config.pull).fraction());
    const double told = config.noise.fraction() / pull;
    const double noise = told == 0 ? 0.01 : told < 0.001 ? 0.001 : told;
    const double one = 1 / (noise * noise);
    return {.level = one, .slope = 0.25 * one, .curvature = 0.01 * one};
  }

  efc_model curve_;
  std::int64_t lowest_, highest_;
  std::uint64_t refused_ = 0;
};

} // namespace vtr::servo
