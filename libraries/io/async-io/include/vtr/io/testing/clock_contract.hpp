// Contract for monotonic clocks (Linux, TSC, virtual). `advance(d)` must let at least `d`
// of the clock's time pass (sleep for real clocks, advance for virtual ones).
// A clock has no failure (decision 0096 item 4): now() is noexcept (item 15, a clock is read
// from interrupt handlers and completion callbacks), checked at compile time here.
#pragma once

#include <vtr/time/time.hpp>

namespace vtr::io::testing {

template <vtr::time::clock C, class Advance>
const char* clock_contract(C& c, Advance advance) {
  using namespace vtr::time;
  static_assert(noexcept(c.now()), "a clock's now() is noexcept (decision 0096 item 15)");
  instant prev = c.now();
  for (int i = 0; i < 10000; ++i) {
    instant t = c.now();
    if (t < prev)
      return "clock went backwards";
    prev = t;
  }
  instant before = c.now();
  advance(milliseconds(2));
  instant after = c.now();
  if (after - before < milliseconds(2))
    return "clock advanced less than the time that passed";
  if (after - before > seconds(5))
    return "clock advanced implausibly far";
  return nullptr;
}

} // namespace vtr::io::testing
