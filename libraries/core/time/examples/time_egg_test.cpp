// Tests the egg timer without waiting for an egg.
#include "egg_timer.hpp"

#include <cstdio>

using namespace vtr;

// guide: test
struct hand_clock {
  time::instant at;
  time::instant now() noexcept { return at; }
};

int main() {
  hand_clock clock;
  const egg_timer egg(time::clock_ref(clock), time::seconds(4 * 60));

  clock.at += time::seconds(4 * 60) - time::nanoseconds(1);
  const bool too_early = egg.ready();
  clock.at += time::nanoseconds(1);
  std::printf("a moment before: %s, at four minutes: %s\n", too_early ? "ready" : "not ready",
              egg.ready() ? "ready" : "not ready");
}
// guide: end
