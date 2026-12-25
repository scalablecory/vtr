// A clock that is right to some microseconds, from a receiver's pulse and its sentences.
// The board is made up: its own clock runs fast by 40 parts in a million, and the receiver
// stops after three seconds.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/nmea/receiver.hpp>
#include <vtr/nmea/writer.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;

// The board's clock `us` microseconds after the first pulse.
time::instant board_clock(std::int64_t us) { return {us * 1000 + us * 1000 / 25'000}; }

void show(const nmea::receiver& gps, time::instant now) {
  if (const auto time = gps.time(now))
    std::printf("%s, good to %.0f us\n", timebase::format(time->utc, {.digits = 6}).c_str(),
                time->good_to.us());
}

int main() {
  nmea::receiver gps({.released = {2026, 1, 1}, .knows_leap_seconds = true});
  std::array<char, nmea::standard_max_length> text;
  for (int second = 0; second < 3; ++second) {
    // guide: pulse
    // In the handler of the pin, or right after it: the moment that the pulse began.
    const time::instant caught = board_clock(second * 1'000'000);
    gps.pulse(caught, {.caught_within = timebase::us(5)});
    // guide: end
    nmea::writer w(text);
    w.address("GPRMC").field(nmea::utc_time{11, 0, std::uint8_t(second), 0, 0}).field("A");
    w.field("5128.6671").field("N").field("00000.0250").field("E").field("0.0").field("0.0");
    w.field("210626").field("").field("").field("A");
    gps.feed(*w.finish(), board_clock(second * 1'000'000 + 300'000));
    show(gps, board_clock(second * 1'000'000 + 500'000));
  }
  std::puts("an hour without the receiver:");
  show(gps, board_clock(3'602'000'000));
}
