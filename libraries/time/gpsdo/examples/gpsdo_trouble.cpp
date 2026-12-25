// Shows what a receiver that jumps does to one clock, and how many receivers it takes to notice.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>
#include <vtr/gpsdo/discipline.hpp>

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;

namespace {
constexpr vtr::estimation::clock_noise wander{.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38};
constexpr double pulse_variance = 2.1e-9 * 2.1e-9;

void jump() {
  // guide: jump
  clocksim::oscillator quartz({.noise = wander}, 7);
  clocksim::gnss_receiver gps({}, 107);
  if (!gps.add_jump(7200, 1e-6)) // after two hours each pulse is 1 us late
    return;

  gpsdo::discipline_config about;
  about.ocxo = wander;
  about.measurement_variance = pulse_variance;
  gpsdo::discipline loop(about);
  for (std::int64_t second = 0; second <= 10800; ++second) {
    const auto pulse = gps.pps(second);
    const auto now = loop.update({pulse.valid, second, quartz.phase() + pulse.error + pulse.qerr});
    loop.applied(now.request);
    if (second == 7199 || second == 7250 || second == 7500 || second == 10800)
      std::printf("second %5lld: GPS is %s, off by %.0f ns\n", static_cast<long long>(second),
                  now.used ? "used" : "refused",
                  std::fabs(quartz.phase() + loop.output_offset()) * 1e9);
    quartz.step(1, 25, 0, loop.steering());
  }
  // guide: end
}

// guide: worst
// How far one liar among `Receivers`, `rate` seconds further off each second, moves the answer.
template <std::size_t Receivers>
double moved(double rate, std::uint64_t seed) {
  gpsdo::clock_ensemble_config<Receivers> about;
  about.local = wander;
  for (auto& receiver : about.members)
    receiver = {.role = gpsdo::member_role::reference, .variance = pulse_variance};
  gpsdo::clock_ensemble<Receivers> all(about);

  clocksim::oscillator quartz({.noise = wander}, seed);
  clocksim::normal_source noise(seed + 100);
  double furthest = 0;
  for (std::int64_t second = 0; second < 7200; ++second) {
    std::array<gpsdo::phase_sample, Receivers> seen;
    for (auto& one : seen)
      one = {true, second, quartz.phase() + 2.1e-9 * noise.normal()};
    if (second >= 1800)
      seen[0].phase += rate * double(second - 1800);
    all.update(seen);
    if (second >= 1800)
      furthest = std::fmax(furthest, std::fabs(all.time().phase - quartz.phase()));
    quartz.step(1);
  }
  return furthest;
}
// guide: end

template <std::size_t Receivers>
double worst_of_nine(double rate) {
  double worst = 0;
  for (std::uint64_t seed = 1; seed <= 9; ++seed)
    worst = std::fmax(worst, moved<Receivers>(rate, seed));
  return worst * 1e9;
}
} // namespace

int main() {
  jump();
  std::puts("\nthe worst of nine tries, in ns\nlie grows by  one receiver     two   three   four");
  for (const double rate : {1e-9, 1e-10, 1e-11, 1e-12})
    std::printf("%5.3f ns/s %14.1f %7.1f %7.1f %6.1f\n", rate * 1e9, worst_of_nine<1>(rate),
                worst_of_nine<2>(rate), worst_of_nine<3>(rate), worst_of_nine<4>(rate));
}
