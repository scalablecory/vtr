// Prints where you are, from what a GPS receiver sends to standard input.
#include <cstdio>
#include <vtr/nmea/nmea.hpp>

namespace nmea = vtr::nmea;

double degrees(const nmea::coordinate& c) { return double(c.nanodegrees()) / 1e9; }

void show_position(const nmea::sentence& s) {
  const auto fix = nmea::parse(s).and_then(nmea::decode_gga);
  if (!fix || fix->quality == 0 || !fix->time || !fix->latitude || !fix->longitude)
    return; // another kind of sentence, or no position yet
  std::printf("%02d:%02d:%02d  %.6f, %.6f  %d satellites\n", fix->time->hour, fix->time->minute,
              fix->time->second, degrees(*fix->latitude), degrees(*fix->longitude),
              fix->satellites.value_or(0));
}

int main() {
  nmea::framer framer;
  for (int c; (c = std::getchar()) != EOF;) {
    const char byte = char(c);
    framer.feed_all({&byte, 1}, show_position);
  }
}
