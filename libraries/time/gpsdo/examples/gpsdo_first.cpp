// Makes a quartz as good as GPS, takes the antenna away for eight hours, and compares how far off
// the clock then is with what the library had promised. Quartz and receiver are simulated.
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/discipline.hpp>

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;

int main() {
  clocksim::oscillator quartz({.y0 = 2e-8, .noise = {.q1 = 1e-24, .q2 = 1e-29}}, 7);
  clocksim::gnss_receiver gps({}, 107);
  const int hour = 3600;
  gps.add_outage(4 * hour, 12 * hour);

  gpsdo::discipline_config about;
  about.ocxo = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // how the quartz wanders, squared
  about.measurement_variance = 2.1e-9 * 2.1e-9;         // a pulse is off by about 2 ns
  gpsdo::discipline loop(about);

  double steering = 0; // the change of frequency that the quartz is held at
  auto mode = gpsdo::mode::warmup;
  for (int second = 0; second < 14 * hour; ++second) {
    // What you measure: the quartz's time at the pulse, less the time the pulse stands for.
    const auto pulse = gps.pps(second);
    const double seen = quartz.phase() + pulse.error + pulse.qerr;
    const auto now = loop.update({.valid = pulse.valid, .second = second, .phase = seen});
    steering += now.request;
    loop.applied(now.request);

    if (now.m != mode) {
      const char* names[] = {"warming up", "closing in", "locked", "on its own", "coming back"};
      std::printf("%2d:%02d  %-11s  off by %5.1f ns\n", second / hour, second % hour / 60,
                  names[int(now.m)], (quartz.phase() + loop.output_offset()) * 1e9);
      mode = now.m;
    }
    if (second == 4 * hour - 1)
      std::printf("       if GPS goes now, in 8 hours it will be within %.0f ns\n",
                  3 * loop.holdover_sigma(8 * hour) * 1e9);
    quartz.step(1, 25, 0, steering);
  }
}
