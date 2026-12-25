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
  const egg_timer egg(time::clock_ref(clock), 4_min);

  clock.at += 4_min - 1_ns;
  const bool too_early = egg.ready();
  clock.at += 1_ns;
  std::printf("a moment before: %s, at four minutes: %s\n", too_early ? "ready" : "not ready",
              egg.ready() ? "ready" : "not ready");
}
// guide: end
