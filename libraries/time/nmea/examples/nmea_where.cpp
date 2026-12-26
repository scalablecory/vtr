// Prints where you are, from what a GPS receiver sends to standard input.
#include <chrono>
#include <cstdio>
#include <vtr/nmea/receiver.hpp>

using namespace vtr;

time::instant now() { return {std::chrono::steady_clock::now().time_since_epoch().count()}; }

int main() {
  nmea::receiver gps({.released = {2026, 1, 1}}); // no date that it sends can be older
  bool heard = false;
  char line[128];
  while (std::fgets(line, sizeof line, stdin)) {
    if (!gps.feed(line, now()))
      continue; // nothing new yet
    heard = true;
    if (const auto at = gps.position(now()))
      std::printf("%.6f, %.6f, give or take %.0f m\n", at->latitude, at->longitude,
                  at->within_metres);
    else
      std::puts(describe(at.error()));
  }
  if (!heard) // not a receiver, or at another speed
    return std::puts(describe(gps.position(now()).error())), 1;
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the positions"), 1;
}
