// Says why no position arrives, from the first few seconds that a receiver sends.
#include <cstdio>
#include <vtr/nmea/nmea.hpp>

namespace nmea = vtr::nmea;

int main() {
  // guide: check
  nmea::framer framer;
  int positions = 0;
  int bytes = 0;
  for (int c; bytes < 2000 && (c = std::getchar()) != EOF; ++bytes) {
    const char byte = static_cast<char>(c);
    framer.feed_all({&byte, 1}, [&](const nmea::sentence& s) {
      const auto fix = nmea::parse(s).and_then(nmea::decode_gga);
      positions += fix && fix->quality > 0;
    });
  }

  const nmea::framer_counters& seen = framer.counters();
  if (bytes == 0)
    std::puts("nothing arrives: check the wire from the receiver's TX");
  else if (seen.sentences == 0)
    std::puts("bytes, but no sentence: is the port's speed the receiver's?");
  else if (seen.rejected() > 0)
    std::printf("%d sentences arrived whole, %d damaged: look at the cable\n",
                static_cast<int>(seen.sentences), static_cast<int>(seen.rejected()));
  else if (positions == 0)
    std::puts("the receiver works and has no position yet: give it sky, and some minutes");
  else
    std::puts("all is well");
  // guide: end
}
