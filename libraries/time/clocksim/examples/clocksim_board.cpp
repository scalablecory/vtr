// Puts a program that asks a GPS receiver for the time on a made-up board, breaks the
// receiver in two ways, and compares what the program says with the truth.
#include <cstdio>
#include <vtr/clocksim/bench.hpp>
#include <vtr/nmea/receiver.hpp>

using namespace vtr;

int main() {
  // guide: board
  clocksim::bench board({.quartz = clocksim::quartz::ocxo}, 3);
  if (!board.gps().add_outage({.from = timebase::s(600), .lasting = timebase::s(1800)}))
    return 1;
  board.gps().miscount({.from = timebase::s(3000), .lasting = timebase::s(400), .by = 2});
  board.stop_after(timebase::s(3600));

  nmea::receiver gps({.released = {2026, 12, 1}}); // the program under test
  while (board.next_second()) {
    gps.feed(board.received(), board.now());
    const auto time = gps.time(board.now());
    if (time && board.seconds() % 300 == 60)
      std::printf("minute %2d: %4.0f ms off, good to %4.0f ms%s\n", int(board.seconds() / 60),
                  (time->tai - board.truth()).seconds_double() * 1e3, time->good_to.ms(),
                  board.caught() ? "" : ", no pulse");
  }
  // guide: end
}
