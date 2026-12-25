// Shows how far a receiver that drifts away takes the time with it, and how many receivers it
// takes to notice.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;

namespace {
constexpr vtr::estimation::clock_noise wander{.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38};
constexpr double pulse_variance = 2.1e-9 * 2.1e-9;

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
  std::puts("the worst of nine tries, in ns\nlie grows by  one receiver     two   three   four");
  for (const double rate : {1e-9, 1e-10, 1e-11, 1e-12})
    std::printf("%5.3f ns/s %14.1f %7.1f %7.1f %6.1f\n", rate * 1e9, worst_of_nine<1>(rate),
                worst_of_nine<2>(rate), worst_of_nine<3>(rate), worst_of_nine<4>(rate));
}
