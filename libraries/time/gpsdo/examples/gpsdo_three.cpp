// Three times beside each other: that of all receivers and clocks together, that of the clock that
// follows the first receiver, and that receiver's own. After six hours the first receiver goes
// wrong by 40 ns, and stays there.
#include <cstdio>
#include <vtr/clocksim/bench.hpp>
#include <vtr/gpsdo/ensemble_clock.hpp>
#include <vtr/nmea/receiver.hpp>

using namespace vtr;
using timebase::ns, timebase::s;

void print(const char* what, const gpsdo::time_quality& time) {
  std::printf("%s %6.1f (%5.1f)", what, time.off.ahead().ns(), time.good_to.ns());
}

int main() {
  clocksim::bench board({.quartz = clocksim::quartz::ocxo}, 7);
  if (!board.gps().add_jump({.from = s(6 * 3600 + 60), .later_by = ns(40)}))
    return 1;
  board.stop_after(s(9 * 3600));
  clocksim::gnss_receiver other({.noise = 6e-9}, 8); // cheaper, with an antenna of its own
  clocksim::oscillator tcxo(clocksim::quartz::tcxo, 9);

  // guide: ensemble
  const gpsdo::receiver mine{.jitter = ns(2.1)};
  gpsdo::clock clock({.quartz = gpsdo::quartz::ovenized,
                      .receiver = mine,
                      .timer_hz = 240'000'000,
                      .knob = {.lowest = 0, .highest = 65535, .pull = timebase::per_million(0.1)}});
  gpsdo::ensemble_clock<3> all(
      {.members = {mine, gpsdo::receiver{.jitter = ns(6)},
                   gpsdo::second_clock{.quartz = gpsdo::quartz::tcxo, .jitter = ns(1)}}});
  // guide: end
  nmea::receiver gps({.released = {2026, 12, 24}});

  gpsdo::attribution blamed;
  std::printf("how far ahead each is, and how good it is, in ns\n");
  while (board.next_second()) {
    gps.feed(board.received(), board.now());
    const auto pulse = other.pps(board.seconds());
    const gpsdo::clock_reading second{.caught = board.count_after(s(pulse.error)),
                                      .correction = s(pulse.qerr)};
    const gpsdo::clock_reading third{.caught = board.count_after(s(0.2 - tcxo.phase()))};
    tcxo.step(s(1));

    // guide: second
    const gpsdo::clock_reading first{.caught = board.caught(),
                                     .correction = board.correction(),
                                     .name = gps.second(board.now())};
    clock.second(first, [&](std::int64_t code) { return board.set_dac(code); });
    all.second(clock, {first, second, third});

    const auto& now = all.times();
    if (board.seconds() % 3600 == 0 && now.receiver) {
      std::printf("%lld h  ", static_cast<long long>(board.seconds() / 3600));
      print("all", now.ensemble);
      print("   quartz", now.quartz);
      print("   receiver", *now.receiver);
      std::printf("\n");
    }
    const auto fault = all.fault();
    if (fault.kind != blamed.kind)
      std::printf("%.2f h  number %d: %s\n", double(board.seconds()) / 3600, fault.member,
                  describe(fault.kind));
    blamed = fault;
    // guide: end
  }
  const auto truth = board.off(*all.time_at(clock, board.count()));
  std::printf("In truth the ensemble is off by %.1f ns.\n", truth.size().ns());
}
