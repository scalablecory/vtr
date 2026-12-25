// Breaks a receiver in four ways, and prints what the clock says.
#include <cstdio>
#include <vtr/clocksim/bench.hpp>
#include <vtr/gpsdo/clock.hpp>
#include <vtr/nmea/receiver.hpp>

using namespace vtr;
using timebase::ns, timebase::s;

int main() {
  // guide: sheet
  gpsdo::clock clock({
      .quartz = gpsdo::quartz::data_sheet({.at_1_s = 4e-11, .at_1000_s = 6e-12}),
      .receiver = {.jitter = ns(2.1), .lasting = ns(1)},
      .timer_hz = 240'000'000,
      .knob = {.lowest = 0, .highest = 65535, .pull = timebase::per_million(0.1)},
  });
  // guide: end
  nmea::receiver from_gps({.released = {2026, 12, 24}});
  clocksim::bench board({.quartz = clocksim::quartz::ocxo}, 7);
  // guide: break
  const auto hour = [](int n) { return s(n * 3600); };
  auto& gps = board.gps();
  if (!gps.add_outage({.from = hour(2), .lasting = s(600)}))
    return 1;
  if (!gps.add_jump({.from = hour(3), .later_by = timebase::us(1)}))
    return 1;
  gps.miscount({.from = hour(5), .lasting = s(30), .by = 1});
  gps.leap_second_at(hour(6));
  board.stop_after(hour(7));

  auto last = gpsdo::event::none;
  while (board.next_second()) {
    from_gps.feed(board.received(), board.now());
    clock.second({.caught = board.caught(),
                  .correction = board.correction(),
                  .name = from_gps.second(board.now())},
                 [&](std::int64_t code) { return board.set_dac(code); });

    const auto& now = clock.status();
    if (now.event != last && now.event != gpsdo::event::none)
      std::printf("%.2f h  %s\n", double(now.seconds) / 3600, describe(now.event));
    last = now.event;
  }
  // guide: end
}
