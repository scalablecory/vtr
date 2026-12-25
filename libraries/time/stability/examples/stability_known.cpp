// Tests a program's measurement with clocks whose answer is known.
#include <cmath>
#include <cstdio>
#include <vtr/stability/steadiness.hpp>

using namespace vtr;

namespace {
// guide: known
// How steady a clock is over 1 and 10 seconds that is ahead by `ns(second)` nanoseconds.
auto measure(auto ns) {
  stability::steadiness<10> clock({.sample_every = timebase::s(1)});
  for (int second = 0; second < 1000; ++second)
    clock.add(timebase::ahead(timebase::ns(ns(second))));
  return clock.table();
}

bool measures_right() {
  // A clock that gains 1 us each second is wrong, and as steady as can be.
  const auto fast = measure([](int second) { return 1000.0 * second; });
  // One that is ahead by 0 and 1 ns in turn: the square root of 2 ns in 1 s; nothing in 10 s.
  const auto shaking = measure([](int second) { return double(second % 2); });
  return fast[0].deviation == 0 && fast[1].deviation == 0 && shaking[1].deviation == 0 &&
         std::fabs(shaking[0].deviation - 1.41421356e-9) < 1e-17;
}
// guide: end
} // namespace

int main() { std::puts(measures_right() ? "measured right" : "measured wrong"); }
