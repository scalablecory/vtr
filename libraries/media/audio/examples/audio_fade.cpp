// Plays rain over and over, fades to birds in two seconds, and to silence at the end.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vtr/audio/player.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
using namespace std::chrono_literals;

int main() {
  const auto rain = vtr::wav::load("rain.wav"), birds = vtr::wav::load("birds.wav");
  if (!rain || !birds) {
    std::printf("%s\n", describe(rain ? birds.error() : rain.error()));
    return 1;
  }

  audio::player garden(audio::stereo(48000));
  if (const auto on = garden.play(*rain, {.again = true}); !on) {
    std::printf("rain.wav: %s\n", describe(on.error())); // six channels, for example
    return 1;
  }

  std::array<float, 2 * 480> block; // what a sound card asks for, a hundredth of a second
  float loudest = 0;
  for (int n = 0; garden.playing(); ++n) {
    if (n == 400 && !garden.fade_to(*birds, 2s))
      return 1;
    if (n == 800)
      garden.stop(3s);
    garden.fill(block);

    for (const float sample : block)
      loudest = std::max(loudest, std::fabs(sample));
    if (n % 100 == 99) {
      const int marks = std::min(20, int(20 * loudest));
      std::printf("second %2d %s\n", n / 100 + 1, &"####################"[20 - marks]);
      loudest = 0;
    }
  }
}
