// Takes the date and time from a GPS receiver on standard input, and prints the first one
// that can be trusted.
#include <chrono>
#include <cstdio>
#include <vtr/core/output.hpp>
#include <vtr/nmea/receiver.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;

time::instant now() { return {std::chrono::steady_clock::now().time_since_epoch().count()}; }

int main() {
  // guide: utc
  nmea::receiver gps({.released = {2026, 1, 1}});
  char line[128];
  while (std::fgets(line, sizeof line, stdin)) {
    gps.feed(line, now());
    if (const auto time = gps.time(now())) {
      std::printf("%s UTC, good to %.0f s\n", timebase::format(time->utc).c_str(),
                  time->good_to.seconds());
      return vtr::end_of_output();
    }
  }
  // guide: end
  std::printf("no time: %s\n", describe(gps.time(now()).error()));
  return 1;
}
