// Lets three clocks run for a week, and says how far off each is. Then a year of a GPS
// receiver whose antenna is gone for an hour each month.
#include <cstdint>
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>

using namespace vtr;

int main() {
  std::puts("                 after an hour     a day           a week");
  std::uint64_t seed = 3; // another seed is another one out of the same box
  using clocksim::quartz;
  for (const auto& kind : {quartz::watch_crystal, quartz::tcxo, quartz::ocxo}) {
    clocksim::oscillator clock(kind, seed++);
    std::printf("%-14s", kind.name);
    for (const int hours : {1, 23, 6 * 24}) {
      clock.run(timebase::s(hours * 3600));
      std::printf("%+13.6f s", clock.offset().ahead().seconds());
    }
    std::puts("");
  }

  clocksim::gnss_receiver gps({}, seed);
  const auto day = timebase::s(86'400);
  if (!gps.add_outage({.from = day * 10, .lasting = timebase::s(3600), .every = day * 30}))
    return 1; // it holds eight different ones
  int missing = 0;
  for (int second = 0; second < 365 * 86'400; ++second)
    missing += gps.pps(second).valid ? 0 : 1;
  std::printf("%d hours without a pulse in a year\n", missing / 3600);
}
