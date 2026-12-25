// Brings a clock right without a jump: it lets the clock run a little faster or slower until
// it agrees (decision 0249).
//
//   servo::clock_steering steer({.time_constant = s(30), .at_most = per_million(500)});
//   set_the_clocks_rate(steer.update(behind(ms(40)), s(1))); // with each measurement
//
// The offset and the rate carry their directions, so the loop cannot be connected
// backwards. It learns how wrong the clock runs by itself and goes on making up for it.
#pragma once

#include <cstdint>

#include <vtr/servo/controller.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::servo {

// What a clock_steering is told.
struct clock_steering_config {
  // How quickly it acts. Short follows quickly, and follows the noise of the measurement
  // too; long is calm and slow.
  timebase::required<timebase::fine_duration> time_constant;
  // The most that the clock's rate may be changed, to either side.
  timebase::required<timebase::parts> at_most;

  // Not a time constant or a limit of zero or less.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const timebase::fine_duration time = time_constant;
    const timebase::parts most = at_most;
    return time.finite() && time.seconds() > 0 && most.finite() && most.fraction() > 0;
  }
};

// The loop: an offset in, the clock's change of rate out.
class clock_steering {
public:
  // A configuration that is not valid() stops the program.
  constexpr explicit clock_steering(const clock_steering_config& config) noexcept
      : loop_({.time_constant = config.time_constant,
               .effect = 1.0, // a clock that is 1 fast gains a second each second
               .least = -(*config.at_most).fraction(),
               .most = (*config.at_most).fraction()}) {}

  // Call it with each measurement: how far the clock is from right, and the time since the
  // measurement before. Returns the whole change to the clock's own rate, not one to add to
  // the last. The time may differ from call to call (controller.hpp). A measurement that is
  // no number is counted and changes nothing.
  constexpr timebase::rate update(timebase::offset off,
                                  timebase::fine_duration since_last) noexcept {
    loop_.update({.wanted = 0, .is = off.ahead().seconds()}, since_last);
    return steered();
  }

  // What the last update returned.
  [[nodiscard]] constexpr timebase::rate steered() const noexcept {
    return timebase::fast(timebase::parts::from_fraction(loop_.output()));
  }
  // The change that holds the clock where it is: by how much it runs wrong by itself, as far
  // as the loop has learned it. Keep it for start_from().
  [[nodiscard]] constexpr timebase::rate holds() const noexcept {
    return timebase::fast(timebase::parts::from_fraction(loop_.holds()));
  }
  // Whether it steers as hard as it may, and for how long by the last update. A clock that
  // stays there runs too wrong to be held.
  [[nodiscard]] constexpr bool at_limit() const noexcept { return loop_.at_limit(); }
  [[nodiscard]] constexpr timebase::fine_duration at_limit_for() const noexcept {
    return loop_.at_limit_for();
  }
  // The measurements that were no number.
  [[nodiscard]] constexpr std::uint64_t refused() const noexcept { return loop_.refused(); }

  // Another time constant from the next update on; what was learned stays. One that is not
  // above zero stops the program.
  constexpr void set_time_constant(timebase::fine_duration time) noexcept {
    loop_.set_time_constant(time);
  }
  // Starts from a rate that is known to hold the clock, say from the last run of the program.
  constexpr void start_from(timebase::rate holding) noexcept {
    loop_.start_from(holding.fast().fraction());
  }

private:
  controller loop_;
};

} // namespace vtr::servo
