// Waits for a very small egg, with the clock of the system.
#include "egg_timer.hpp"

#include <chrono>
#include <cstdio>
#include <thread>

using namespace vtr;

// The standard library's clock, as a clock for vtr.
struct system_clock {
  time::instant now() noexcept {
    const auto since = std::chrono::steady_clock::now().time_since_epoch();
    return {std::chrono::duration_cast<std::chrono::nanoseconds>(since).count()};
  }
};

int main() {
  system_clock clock;
  const time::instant start = clock.now();
  const egg_timer egg(time::clock_ref(clock), time::milliseconds(30));

  while (!egg.ready())
    std::this_thread::sleep_for(std::chrono::nanoseconds(egg.left().ns));

  const time::duration took = clock.now() - start;
  std::printf("the egg is ready, and not too early: %s\n",
              took >= time::milliseconds(30) ? "yes" : "no");
}
