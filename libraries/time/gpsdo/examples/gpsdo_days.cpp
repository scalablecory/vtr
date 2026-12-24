// How a clock with one good receiver, and one with several of which one lies, fare over nine
// simulated days: how often a loop refuses GPS without a reason, and how far off it gets.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>
#include <vtr/gpsdo/discipline.hpp>
#include <vtr/gpsdo/pps.hpp>

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;

namespace {
constexpr vtr::estimation::clock_noise wander{.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38};
constexpr double pulse_variance = 2.1e-9 * 2.1e-9;
constexpr std::int64_t day = 86400, settled = 7200;

struct measuring {
  const char* name;
  bool corrected; // the receiver reports how far each pulse missed
  bool timer;     // a timer at 240 MHz catches the pulse, else its time is known exactly
  double allowance;
  double slow = 0; // an error of this size too, which takes some 100 seconds to change
};

void one_receiver(const measuring& how) {
  int least = 1 << 30, most = 0;
  double worst = 0;
  for (std::uint64_t seed = 1; seed <= 9; ++seed) {
    clocksim::oscillator quartz({.y0 = 2e-8, .noise = wander}, seed);
    clocksim::gnss_receiver gps({}, seed + 100);
    gpsdo::discipline_config about;
    about.ocxo = wander;
    about.measurement_variance = pulse_variance + how.slow * how.slow;
    about.monitor.bias_allowance = how.allowance;
    clocksim::normal_source random(seed + 200);
    double slow = 0;
    gpsdo::discipline loop(about);
    gpsdo::pps_phase<32> times({.capture_hz = 240'000'000});

    int refusals = 0;
    bool trusted = true;
    double start = 0; // the timer's zero is anywhere within a second: only changes count
    for (std::int64_t second = 0; second < day; ++second) {
      const auto pulse = gps.pps(second);
      const double correction = how.corrected ? pulse.qerr : 0;
      gpsdo::phase_sample seen{true, second, quartz.phase() + pulse.error + correction};
      if (how.timer) {
        const double exact = seen.phase;
        const auto caught =
            clocksim::capture_count(double(second) + 1 + pulse.error, quartz.phase(), 240e6, 32);
        seen = times.add(caught, second, correction);
        start = second == 0 ? seen.phase - exact : start;
      }
      if (how.slow > 0) {
        slow = 0.99 * slow + std::sqrt(1 - 0.99 * 0.99) * how.slow * random.normal();
        seen.phase += slow;
      }
      loop.applied(loop.update(seen).request);
      const bool refused = loop.current_mode() == gpsdo::mode::holdover;
      refusals += refused && trusted;
      trusted = !refused;
      if (second >= settled)
        worst = std::max(worst, std::fabs(quartz.phase() + loop.output_offset() + start));
      quartz.step(1, 25, 0, loop.steering());
    }
    least = std::min(least, refusals);
    most = std::max(most, refusals);
  }
  std::printf("%-32s %3d to %3d %8.1f ns\n", how.name, least, most, worst * 1e9);
}

template <std::size_t Receivers>
void several(double rate) {
  int least = 1 << 30, most = 0, named = 0;
  double nearest = 1, worst = 0, believed = 0;
  for (std::uint64_t seed = 1; seed <= 9; ++seed) {
    gpsdo::clock_ensemble_config<Receivers> about;
    about.local = wander;
    for (auto& receiver : about.members)
      receiver = {.role = gpsdo::member_role::reference, .variance = pulse_variance};
    gpsdo::clock_ensemble<Receivers> all(about);
    clocksim::oscillator quartz({.y0 = 2e-8, .noise = wander}, seed);
    std::array<clocksim::gnss_receiver, 4> receivers{
        {{{}, 10 * seed}, {{}, 10 * seed + 1}, {{}, 10 * seed + 2}, {{}, 10 * seed + 3}}};
    std::array<bool, Receivers> trusted;
    trusted.fill(true);
    int refusals = 0;
    double furthest = 0;
    std::int64_t first = day;
    for (std::int64_t second = 0; second < day; ++second) {
      std::array<gpsdo::phase_sample, Receivers> seen;
      for (std::size_t i = 0; i < Receivers; ++i) {
        const auto pulse = receivers[i].pps(second);
        seen[i] = {true, second, quartz.phase() + pulse.error + pulse.qerr};
      }
      if (second >= settled)
        seen[0].phase += rate * double(second - settled);
      const auto fault = all.update(seen).fault;
      for (std::size_t i = 0; i < Receivers; ++i) {
        const bool refused = all.status(i).state == gpsdo::source_state::quarantined;
        refusals += refused && trusted[i] && (i > 0 || rate == 0);
        trusted[i] = !refused;
      }
      if (second >= settled) {
        if (fault.kind == gpsdo::blame::member && fault.member == 0)
          first = std::min(first, second - settled);
        believed += all.status(0).used;
        furthest = std::max(furthest, std::fabs(all.time().phase - quartz.phase()));
      }
      quartz.step(1);
    }
    least = std::min(least, refusals);
    most = std::max(most, refusals);
    nearest = std::min(nearest, furthest);
    worst = std::max(worst, furthest);
    named += first < 60;
  }
  std::printf("%zu, %-26s %3d to %3d %8.1f to %.1f ns", Receivers,
              rate > 0 ? "one off by 0.1 ns/s" : "all good", least, most, nearest * 1e9,
              worst * 1e9);
  if (rate > 0)
    std::printf("; named within a minute: %d of 9, believed %.0f%%", named,
                100 * believed / double(9 * (day - settled)));
  std::puts("");
}
} // namespace

int main() {
  std::puts("one good receiver            refused, times a day  worst error");
  one_receiver({"exact times, corrected", true, false, 0});
  one_receiver({"exact times, not corrected", false, false, 0});
  one_receiver({"the same, allowing 4 ns", false, false, 4e-9});
  one_receiver({"a 240 MHz timer", true, true, 0});
  one_receiver({"the same, allowing 2.1 ns", true, true, 2.1e-9});
  one_receiver({"1 ns that comes and goes slowly", true, false, 0, 1e-9});
  one_receiver({"the same, allowing 3 ns", true, false, 3e-9, 1e-9});

  std::puts("\nseveral receivers    a good one refused, a day  furthest off");
  several<4>(0);
  several<2>(1e-10);
  several<4>(1e-10);
}
