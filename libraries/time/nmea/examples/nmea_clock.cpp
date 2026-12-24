// Takes the date and time from a GPS receiver on standard input, and prints the first one
// that can be trusted.
#include <chrono>
#include <cstdio>
#include <format>
#include <optional>
#include <vtr/nmea/nmea.hpp>

namespace nmea = vtr::nmea;
using namespace std::chrono;

// guide: utc
constexpr sys_days released = 2026y / January / 1; // no time this program sees is older

std::optional<sys_seconds> utc(const nmea::sentence& s) {
  const auto fix = nmea::parse(s).and_then(nmea::decode_rmc);
  if (!fix || !fix->fix_ok() || !fix->date || !fix->time)
    return std::nullopt;
  const nmea::civil_date date = fix->date->in_century_from(1980); // GPS began in 1980
  sys_days day = year(date.year) / date.month / date.day;
  while (day < released) // GPS counts weeks to 1024 and starts again
    day += weeks(1024);
  return day + seconds(fix->time->second_of_day());
}
// guide: end

int main() {
  nmea::framer framer;
  std::optional<sys_seconds> now;
  for (int c; !now && (c = std::getchar()) != EOF;) {
    const char byte = static_cast<char>(c);
    framer.feed_all({&byte, 1}, [&](const nmea::sentence& s) { now = utc(s); });
  }
  if (!now) {
    std::puts("no time: the receiver had no fix");
    return 1;
  }
  const auto line =
      std::format("{:%F %T} UTC, Unix time {}", *now, now->time_since_epoch().count());
  std::puts(line.c_str());
}
