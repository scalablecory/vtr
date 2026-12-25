// A drum that is too loud: turned down before it is heard, and not cut off.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/signal_envelope/ahead.hpp>

namespace envelope = vtr::signal_envelope;

// A tenth of a second at 48000 samples a second: a quiet tone, and a drum at 50 ms.
std::vector<float> beat() {
  std::vector<float> sound(4800);
  for (int i = 0; i < std::ssize(sound); ++i) {
    const double since = i - 2400;
    sound[i] = float(0.3 * std::sin(0.03 * i));
    if (since >= 0)
      sound[i] += float(2.5 * std::exp(-since / 200) * std::cos(0.05 * since));
  }
  return sound;
}

int main() {
  const std::vector<float> sound = beat();
  std::vector<float> out(sound.size());
  std::vector<double> gains(sound.size());

  // guide: ahead
  envelope::ahead<> gain(48000, {.ahead_seconds = 0.0015, .release_seconds = 0.02});
  const int late = int(gain.frames()); // the sound waits, until its gain is there
  for (int i = 0; i < std::ssize(sound) + late; ++i) {
    const double size = i < std::ssize(sound) ? std::fabs(sound[i]) : 0;
    const double now = gain.follow(size > 1 ? 1 / size : 1); // no more than full scale
    if (i >= late)
      out[i - late] = float((gains[i - late] = now) * sound[i - late]);
  }
  // guide: end

  std::printf("loudest %.2f, and now %.2f\n", *std::ranges::max_element(sound),
              *std::ranges::max_element(out));
  for (const int ms : {40, 49, 50, 60, 70, 99})
    std::printf("%2d ms: gain %.2f\n", ms, gains[ms * 48]);
}
