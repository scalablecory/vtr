// Writes sentences: an order for a receiver, and what a receiver that does not exist sends.
#include <array>
#include <cstdio>
#include <vtr/nmea/nmea.hpp>

namespace nmea = vtr::nmea;

// What the test is of: your program's handler, in place of this one.
void show(const nmea::sentence& s) {
  const auto fix = nmea::parse(s).and_then(nmea::decode_gga);
  std::puts(fix && fix->quality > 0 ? "a position" : "no position");
}

int main() {
  // guide: order
  std::array<char, nmea::standard_max_length> text;
  // For a MediaTek receiver: a position every 200 ms.
  const auto order = nmea::writer(text).address("PMTK220").field(200).finish();
  if (order)
    std::fwrite(order->data(), 1, order->size(), stdout);
  // guide: end

  // guide: fake
  nmea::framer framer;
  for (const int quality : {0, 1}) { // no fix, then one
    nmea::writer w(text);
    w.address("GPGGA").field(nmea::utc_time{.hour = 12, .minute = 35, .second = 19});
    w.field("4807.038").field("N").field("01131.000").field("E");
    w.field(quality).field("08").field("0.9");
    w.field("545.4").field("M").field("46.9").field("M").field("").field("");
    if (const auto sent = w.finish())
      framer.feed_all(*sent, show); // show: what your program does with a sentence
    else
      std::puts(describe(sent.error()));
  }
  // guide: end
}
