// A drum with a long boom. Turns the boom down, and then, while it plays, gives the drum
// some of its first blow back.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio_dynamics/band.hpp>

namespace dynamics = vtr::audio_dynamics;

int main() {
  const int rate = 48000;
  dynamics::config settings; // its amount is 0: nothing happens yet
  settings.frequency_hz = 60;
  settings.curve = {.threshold_db = -30, .ratio = 10, .range_db = 18};
  settings.engage_seconds = 0.005;
  settings.recover_seconds = 0.05;
  settings.fast_seconds = 0.01;
  settings.onset_db = 1;
  settings.onset_width_db = 3;
  const auto plan = dynamics::prepare(rate, settings);
  std::array<vtr::signal_filter::section_state, 1> filter;
  std::array<dynamics::group_state, 1> control;
  std::array<dynamics::group_geometry, 1> link;
  std::array<double, 1> bands, energy;
  dynamics::processor band;
  if (!plan || !band.bind(*plan, {.channels = 1}, {filter, control, link, bands, energy}))
    return 1;

  std::puts("             the blow   the boom");
  const auto play = [&](const char* name) { // two seconds; measures the last of four blows
    double blow = 0, boom = 0;
    for (int i = 0; i < 2 * rate; ++i) {
      const double t = double(i % (rate / 2)) / rate;
      double sample = 0.8 * (0.35 + 0.65 * std::exp(-t / 0.03)) * std::exp(-6 * t) *
                      std::sin(377 * t + 6 * (1 - std::exp(-t / 0.02)));
      if (!band.process(std::span(&sample, 1)))
        return false;
      if (i >= 3 * rate / 2)
        (t < 0.05 ? blow : boom) += sample * sample / rate;
    }
    std::printf("%-12s %5.1f dB   %5.1f dB\n", name, 10 * std::log10(blow / 0.05),
                10 * std::log10(boom / 0.45));
    return true;
  };
  // guide: controls
  if (!play("as it is"))
    return 1;
  if (!band.set_controls({.amount = 1, .punch_preserve = 0}) || !play("held back"))
    return 1;
  if (!band.set_controls({.amount = 1, .punch_preserve = 1}) || !play("with punch"))
    return 1;
  // guide: end
}
