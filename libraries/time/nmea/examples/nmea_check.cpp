// Says why no position arrives, from the first few seconds that a receiver sends.
#include <chrono>
#include <cstdio>
#include <vtr/nmea/receiver.hpp>

using namespace vtr;

time::instant now() { return {std::chrono::steady_clock::now().time_since_epoch().count()}; }

int main() {
  // guide: check
  nmea::receiver gps({.released = {2026, 1, 1}});
  char heard[2000];
  const std::size_t size = std::fread(heard, 1, sizeof heard, stdin);
  gps.feed({heard, size}, now());

  if (const auto at = gps.position(now()); !at)
    std::puts(describe(at.error()));
  else if (const auto damaged = gps.counters().rejected(); damaged > 0)
    std::printf("%d sentences arrived whole, %d damaged: look at the cable\n",
                int(gps.counters().sentences), int(damaged));
  else
    std::puts("all is well");
  // guide: end
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the answer"), 1;
}
