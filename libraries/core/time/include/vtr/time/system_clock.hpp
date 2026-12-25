// The system's monotonic clock, for programs with a standard library that has one: Linux
// and Windows (decision 0252 item 18). It is std::chrono::steady_clock, whose times are
// CLOCK_MONOTONIC's and the performance counter's, on which the deadlines of an io_uring
// ring and of a completion port are as well.
//
// An image has a board's clock instead, and does not link this one.
#pragma once

#include <vtr/time/time.hpp>

namespace vtr::time {

// Has no state: any two of them tell the same time. Any thread may use it.
struct system_clock {
  [[nodiscard]] instant now() const noexcept;
  // Stops the calling thread until then, or a little longer; not at all for a time that has
  // passed.
  static void sleep_until(instant when) noexcept;
};
static_assert(clock<system_clock>);

} // namespace vtr::time
