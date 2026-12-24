// Prints course and speed from VTG, a sentence that the library has no decoder for.
#include <cstdio>
#include <optional>
#include <vtr/nmea/nmea.hpp>

namespace nmea = vtr::nmea;

// guide: decoder
// $--VTG,course,T,magnetic course,M,knots,N,km/h,K
struct vtg {
  std::optional<nmea::decimal> course, speed_kmh;
};

nmea::decoded<vtg> decode_vtg(const nmea::parsed& p) {
  vtg out;
  nmea::field_reader fields(p.fields);
  if (p.type != "VTG") {
    fields.fail_address(nmea::errc::wrong_sentence);
  } else if (nmea::require_fields(p, 8, fields)) {
    out.course = fields.next(nmea::parse_decimal);
    fields.unit('T');
    fields.next(nmea::parse_decimal); // the magnetic course
    fields.unit('M');
    fields.next(nmea::parse_decimal); // knots
    fields.unit('N');
    out.speed_kmh = fields.next(nmea::parse_decimal);
    fields.unit('K');
  }
  return fields.result(out);
}
// guide: end

// guide: use
void show_speed(const nmea::sentence& s) {
  const auto motion = nmea::parse(s).and_then(decode_vtg);
  if (!motion || !motion->course || !motion->speed_kmh)
    return;
  const auto tenths = motion->speed_kmh->at_scale(1); // whole tenths of a km/h
  const auto degrees = motion->course->at_scale(0);
  if (tenths && degrees)
    std::printf("%.1f km/h towards %.0f degrees\n", double(*tenths) / 10, double(*degrees));
}
// guide: end

int main() {
  nmea::framer framer;
  for (int c; (c = std::getchar()) != EOF;) {
    const char byte = static_cast<char>(c);
    framer.feed_all({&byte, 1}, show_speed);
  }
}
