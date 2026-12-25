// Prints where you are, from what a GPS receiver sends to standard input.
#include <chrono>
#include <cstdio>
#include <vtr/nmea/receiver.hpp>

using namespace vtr;

time::instant now() { return {std::chrono::steady_clock::now().time_since_epoch().count()}; }

int main() {
  nmea::receiver gps({.released = {2026, 1, 1}}); // no date that it sends can be older
  for (int c; (c = std::getchar()) != EOF;) {
    if (!gps.feed(char(c), now()))
      continue; // nothing new yet
    if (const auto at = gps.position(now()))
      std::printf("%.6f, %.6f, give or take %.0f m\n", at->latitude, at->longitude,
                  at->within_metres);
    else
      std::puts(describe(at.error()));
  }
}
