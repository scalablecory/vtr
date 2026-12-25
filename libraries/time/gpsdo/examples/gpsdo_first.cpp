// A clock that follows a GPS receiver, for fourteen hours, eight of them without it. The board is
// simulated: a quartz in an oven, a DAC whose voltage pulls it, a timer that the quartz runs and
// that catches the receiver's pulse, and a serial line for the receiver's sentences.
#include <cmath>
#include <cstdio>
#include <vtr/clocksim/bench.hpp>
#include <vtr/gpsdo/clock.hpp>
#include <vtr/nmea/receiver.hpp>

using namespace vtr;
using timebase::ns, timebase::s;

int main() {
  gpsdo::clock clock({
      .quartz = gpsdo::quartz::ovenized,
      .receiver = {.jitter = ns(5)}, // its data sheet, "1PPS accuracy"
      .timer_hz = 240'000'000,
      .knob = {.lowest = 0, .highest = 65535, .pull = timebase::per_million(0.1)}, // the DAC
  });
  nmea::receiver gps({.released = {2026, 12, 24}}); // no date that it sends can be older

  clocksim::bench board({.quartz = clocksim::quartz::ocxo}, 7);
  if (!board.gps().add_outage({.from = s(4 * 3600), .lasting = s(8 * 3600)}))
    return 1;
  board.stop_after(s(14 * 3600));

  auto before = clock.status().mode;
  while (board.next_second()) {
    gps.feed(board.received(), board.now());
    clock.second({.caught = board.caught(),
                  .correction = board.correction(), // if your receiver reports one
                  .name = gps.second(board.now())},
                 [&](std::int64_t code) { return board.set_dac(code); });

    const auto& now = clock.status();
    if (now.seconds == 4 * 3600)
      std::printf("       alone for 8 hours it would be good to %.0f ns\n",
                  clock.after(s(8 * 3600)).ns());
    const auto time = clock.time_at(board.count());
    if (now.mode != before && time)
      std::printf("%2d:%02d  %-12s good to %6.1f ns, off by %6.1f ns\n", int(now.seconds / 3600),
                  int(now.seconds / 60 % 60), describe(now.mode), now.good_to.ns(),
                  std::fabs(board.off(*time).ahead().ns())); // which only a simulation knows
    before = now.mode;
  }
}
