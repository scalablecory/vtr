// Waits for a very small egg, with the clock of the system.
#include "egg_timer.hpp"

#include <cstdio>
#include <vtr/time/system_clock.hpp>
#include <vtr/time/text.hpp>

using namespace vtr;

int main() {
  time::system_clock clock;
  const time::instant start = clock.now();
  const egg_timer egg(time::clock_ref(clock), 30_ms);

  while (!egg.ready())
    clock.sleep_until(clock.now() + egg.left());

  const time::duration took = clock.now() - start;
  std::printf("the egg is ready after %s\n", time::text(took).c_str());
}
