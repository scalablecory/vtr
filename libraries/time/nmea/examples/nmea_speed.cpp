// Prints how sure a Garmin receiver is of its position, from a sentence that the library
// has no decoder for, and how fast it goes, from one that it has.
#include <cstdio>
#include <optional>
#include <vtr/nmea/decode.hpp>
#include <vtr/nmea/framer.hpp>

namespace nmea = vtr::nmea;

// guide: decoder
// $PGRME,horizontal,M,vertical,M,spherical,M: Garmin's estimate of its errors
struct garmin_errors {
  std::optional<nmea::decimal> on_the_ground, in_height;

  static nmea::decoded<garmin_errors> from(const nmea::parsed& p) {
    garmin_errors out;
    nmea::field_reader fields(p.fields);
    if (!nmea::is_proprietary(p, "GRM", "E")) {
      fields.fail_address(nmea::errc::wrong_sentence);
    } else if (nmea::require_fields(p, 4, fields)) {
      out.on_the_ground = fields.next(nmea::parse_decimal);
      fields.unit('M');
      out.in_height = fields.next(nmea::parse_decimal);
      fields.unit('M');
    }
    return fields.result(out);
  }
};
// guide: end

// guide: use
bool show(const nmea::sentence& s) { // whether it was one of the two
  if (const auto errors = nmea::decode<garmin_errors>(s); errors && errors->on_the_ground) {
    if (const auto decimetres = errors->on_the_ground->at_scale(1))
      return std::printf("within %.1f m\n", double(*decimetres) / 10) > 0;
  } else if (const auto motion = nmea::decode<nmea::vtg>(s); motion && motion->speed_kmh) {
    if (const auto tenths = motion->speed_kmh->at_scale(1)) // whole tenths of a km/h
      return std::printf("%.1f km/h\n", double(*tenths) / 10) > 0;
  }
  return false;
}
// guide: end

int main() {
  nmea::framer framer;
  bool any = false;
  char line[128];
  while (std::fgets(line, sizeof line, stdin))
    framer.feed_all(line, [&any](const nmea::sentence& s) { any = show(s) || any; });
  if (!any)
    return std::puts("no speed came, and no estimate of the errors"), 1;
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the speeds"), 1;
}
