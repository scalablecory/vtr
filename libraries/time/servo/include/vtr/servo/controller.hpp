// A loop that brings something to where it is wanted by changing how fast it moves: a tank
// by its valve, a carriage by its motor (decision 0249). For a clock, use clock_steering.
//
//   servo::controller valve({.time_constant = s(30), .effect = 0.2, .least = 0, .most = 1});
//   open = valve.update({.wanted = 50, .is = litres}, s(1)); // each second
//
// A PI loop with its gains made from a time and an effect (pi_gains, pi.hpp). It learns what
// goes on by itself, such as a leak, and makes up for it. While its output is at an end of
// the knob it learns nothing more in that direction, so it has nothing to unlearn when it
// comes back, and one wild measurement does not make it forget. It tells how long it has
// been at an end, and how many measurements were no number.
#pragma once

#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/servo/pi.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::servo {

// What a controller is told.
struct controller_config {
  // How quickly it acts. Short follows quickly, and follows the noise of the measurement
  // too; long is calm and slow.
  timebase::required<timebase::fine_duration> time_constant;
  // What an output of 1 does to the measured value in a second. Negative if it goes down.
  timebase::required<double> effect;
  // The ends of the knob.
  timebase::required<double> least, most;

  // Not a time constant of zero or less, no effect, or ends that are the wrong way round.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const timebase::fine_duration time = time_constant;
    return time.finite() && time.seconds() > 0 && fmath::isfinite(*effect) && *effect != 0 &&
           fmath::isfinite(*least) && fmath::isfinite(*most) && *least < *most;
  }
};

// The two numbers that are easily exchanged, by name.
struct reading {
  double wanted = 0.0;
  double is = 0.0;
};

// The loop: a reading in, the knob's position out.
class controller {
public:
  // A configuration that is not valid() stops the program.
  constexpr explicit controller(const controller_config& config) noexcept : config_(config) {
    VTR_ASSERT(config.valid());
    learned_ = output_ = within(0);
  }

  // Call it with each measurement, and the time since the one before (since the first output
  // was set, for the first). Returns the output to set. The time may differ from call to
  // call. A loop that hears less than three times in its time constant would swing, so it
  // then acts as calmly as if the time constant were three of these times.
  //
  // A measurement that is no number, or a negative time, is counted and changes nothing.
  constexpr double update(reading at, timebase::fine_duration since_last) noexcept {
    const double error = at.wanted - at.is, seconds = since_last.seconds();
    if (!fmath::isfinite(error) || !since_last.finite() || seconds < 0) {
      ++refused_;
      return output_;
    }
    const double told = (*config_.time_constant).seconds();
    const auto gains = pi_gains::from_time_constant(told > 3 * seconds ? told : 3 * seconds);
    const double more = gains.ki / config_.effect * error * seconds;
    const double asked = gains.kp / config_.effect * error + learned_ + more;

    const bool was_at_limit = at_limit();
    output_ = within(asked);
    // Further out than the knob goes, nothing is learned. (An error that leads back never
    // asks for that: what was learned is within the ends.)
    if (output_ == asked)
      learned_ += more;
    at_limit_for_ = was_at_limit && at_limit() ? at_limit_for_ + since_last : timebase::s(0);
    return output_;
  }

  // What the last update returned. Before the first, zero, or the end that is nearest to it.
  [[nodiscard]] constexpr double output() const noexcept { return output_; }
  // The output that holds the value where it is, as far as the loop has learned it. Keep it
  // for start_from().
  [[nodiscard]] constexpr double holds() const noexcept { return learned_; }

  // Whether the output is at one of its ends, and for how long by the last update. A loop
  // that stays there has too little strength, or its effect has the wrong sign. (A valve
  // that rests closed is at its end too.)
  [[nodiscard]] constexpr bool at_limit() const noexcept {
    return output_ == *config_.least || output_ == *config_.most;
  }
  [[nodiscard]] constexpr timebase::fine_duration at_limit_for() const noexcept {
    return at_limit_for_;
  }
  // The measurements that were no number, and the times that ran backwards.
  [[nodiscard]] constexpr std::uint64_t refused() const noexcept { return refused_; }

  // Another time constant from the next update on; what was learned stays. One that is not
  // above zero stops the program.
  constexpr void set_time_constant(timebase::fine_duration time) noexcept {
    config_.time_constant = time;
    VTR_ASSERT(config_.valid());
  }
  // Starts from an output that is known to hold the value where it is, instead of learning
  // it. One that is no number stops the program.
  constexpr void start_from(double holding) noexcept {
    VTR_ASSERT(fmath::isfinite(holding));
    learned_ = output_ = within(holding);
    at_limit_for_ = timebase::s(0);
  }

private:
  [[nodiscard]] constexpr double within(double asked) const noexcept {
    return asked < *config_.least ? *config_.least : asked > *config_.most ? *config_.most : asked;
  }

  controller_config config_;
  double learned_ = 0.0; // the integral: what goes on by itself takes this much
  double output_ = 0.0;
  timebase::fine_duration at_limit_for_{};
  std::uint64_t refused_ = 0;
};

} // namespace vtr::servo
