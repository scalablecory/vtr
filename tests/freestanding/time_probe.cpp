// The time libraries' templates and inline code, compiled freestanding for every no-OS
// preset, the 32-bit ones included (decision 0249).
#include <cstddef>
#include <string_view>

#include <vtr/nmea/receiver.hpp>
#include <vtr/timebase/text.hpp>
#include <vtr/timebase/units.hpp>

namespace {
namespace timebase = vtr::timebase;

double units_read() {
  const auto off = timebase::fast(timebase::per_million(5)).gained_in(timebase::s(60));
  return off.behind().us() + timebase::fine_duration(vtr::time::seconds(1)).ns();
}
double receiver_asked(std::string_view bytes, vtr::time::instant now) {
  vtr::nmea::receiver gps({.released = {2026, 1, 1}});
  gps.pulse(now, {.caught_within = timebase::us(5)});
  gps.feed(bytes, now);
  const auto at = gps.position(now);
  const auto time = gps.time(now);
  return (at ? at->within_metres : 0) + (time ? time->good_to.seconds() : 0);
}
std::size_t moment_shown(const timebase::utc_time& utc) {
  return timebase::format(utc, {.digits = 9, .minutes_east = 60}).view().size();
}
} // namespace

extern "C" double vtr_time_probe(const timebase::utc_time* utc);
extern "C" double vtr_time_probe(const timebase::utc_time* utc) {
  return units_read() + static_cast<double>(moment_shown(*utc)) +
         receiver_asked("$GPRMC,1*00\r\n", {utc->posix});
}
