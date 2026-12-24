// Finds out how good a quartz and three receivers are, from nothing but a day of their readings.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/characterize.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;

namespace {
clocksim::oscillator quartz({.y0 = 2e-8, .noise = {.q1 = 1e-22, .q2 = 1e-27}}, 1);
clocksim::normal_source noise(2);

std::array<gpsdo::phase_sample, 3> read_all(std::int64_t second) {
  quartz.step(1);
  std::array<gpsdo::phase_sample, 3> seen;
  const std::array<double, 3> jitter{2e-9, 3e-9, 8e-9}; // what the program is to find out
  for (std::size_t i = 0; i < 3; ++i)
    seen[i] = {true, second, quartz.phase() + jitter[i] * noise.normal()};
  return seen;
}
} // namespace

int main() {
  gpsdo::clock_ensemble_config<3> about;
  for (auto& receiver : about.members)
    receiver.role = gpsdo::member_role::reference;

  // guide: learn
  static gpsdo::characterizer<3, 13> learn; // three receivers, over 1, 2, 4 ... 4096 seconds
  for (std::int64_t second = 0; second < 86400; ++second)
    learn.add(read_all(second));

  const int found = int(learn.configure(about, {true, true, true, true})); // the quartz, and all
  // guide: end
  std::printf("found %d of 4\nquartz: q1 %.1e, q2 %.1e\n", found, about.local.q1, about.local.q2);
  for (const auto& receiver : about.members)
    std::printf("a receiver jitters by %.1f ns\n", std::sqrt(receiver.variance) * 1e9);
}
