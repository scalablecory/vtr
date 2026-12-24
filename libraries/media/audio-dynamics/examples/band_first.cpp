// A bass line in a room that booms: each D comes out four times too loud. Holds those notes
// back, and leaves the others nearly alone.
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <span>
#include <vtr/audio_dynamics/band.hpp>

namespace dynamics = vtr::audio_dynamics;

int main() {
  const int rate = 48000; // samples a second

  dynamics::config settings;
  settings.frequency_hz = 73; // the D
  settings.q = 1.5;
  settings.amount = 1; // all of what the next line asks for
  settings.curve = {.threshold_db = -24, .ratio = 10, .range_db = 18};
  settings.fast_seconds = 0.01; // notice a note, and let go of it, sooner than usual
  settings.body_seconds = 0.03;
  settings.engage_seconds = 0.005;
  settings.recover_seconds = 0.05;
  const auto plan = dynamics::prepare(rate, settings);
  if (!plan)
    return 1;

  // What it works with, for one channel.
  std::array<vtr::signal_filter::section_state, 1> filter;
  std::array<dynamics::group_state, 1> control;
  std::array<dynamics::group_geometry, 1> link;
  std::array<double, 1> bands, energy;
  dynamics::processor band;
  if (!band.bind(*plan, {.channels = 1}, {filter, control, link, bands, energy}))
    return 1;

  const struct {
    const char* name;
    double hz, loudness;
  } notes[]{{"A", 55, 0.15},   {"D", 73.4, 0.6}, {"E", 82.4, 0.15}, {"G", 98, 0.15},
            {"D", 73.4, 0.6}, {"A", 55, 0.15},  {"G", 98, 0.15},   {"E", 41.2, 0.15}};
  for (const auto& note : notes) {
    double before = 0, after = 0;
    for (int i = 0; i < rate / 2; ++i) {
      const double turn = 2 * std::numbers::pi * note.hz * i / rate;
      const double pluck = note.loudness * (std::sin(turn) + 0.3 * std::sin(2 * turn));
      double sample = pluck * std::exp(-3.0 * i / rate);
      before += sample * sample;
      if (!band.process(std::span(&sample, 1)))
        return 1;
      after += sample * sample;
    }
    std::printf("%s %5.1f dB, now %5.1f dB\n", note.name, 10 * std::log10(before / (rate / 2)),
                10 * std::log10(after / (rate / 2)));
  }
}
