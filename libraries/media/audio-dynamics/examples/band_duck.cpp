// Music that makes room while someone speaks: one sound turns another one down.
#include <cmath>
#include <cstdio>
#include <vtr/audio_dynamics/control.hpp>

namespace dynamics = vtr::audio_dynamics;

int main() {
  const int rate = 48000;
  // guide: duck
  // Listens to the voice. The music goes down by up to 12 dB in a moment, and comes back slowly.
  dynamics::controller_config settings;
  settings.curve = {.threshold_db = -40, .ratio = 10, .range_db = 12};
  settings.engage_seconds = 0.05;
  settings.recover_seconds = 0.4;
  const auto plan = dynamics::control_plan::prepare(rate, settings);
  if (!plan)
    return 1;

  dynamics::group_state state; // what it remembers
  const auto duck = [&](double music, double voice) {
    const auto next = dynamics::controller::evaluate(*plan, state, voice * voice,
                                                     {.amount = 1, .punch_preserve = 0});
    if (next)
      state = *next;
    else
      voice = 0; // it was no number: leave it out, and the music as low as it was
    return music * std::pow(10, state.gain_db / 20) + voice;
  };
  // guide: end

  double largest = 0;
  for (int i = 0; i < 6 * rate; ++i) {
    const double t = double(i) / rate;
    const bool speaks = t >= 1 && t < 3;
    const double voice = speaks ? 0.3 * std::sin(1100 * t) * std::sin(12 * t) : 0;
    largest = std::fmax(largest, std::fabs(duck(0.4 * std::sin(2000 * t), voice)));
    if (i % (rate / 2) == rate / 4)
      std::printf("%.2f s  music %5.1f dB%s\n", t, state.gain_db, speaks ? "  voice" : "");
  }
  return largest < 1 ? 0 : 1;
}
