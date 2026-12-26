// Writes telephone.wav: a guitar plays a tune, and plays it again through a telephone.
#include <array>
#include <cstdio>
#include <random>
#include <vector>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/filter_design/bands.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio_process;

constexpr int rate = 48000; // samples a second

// Eight plucked strings: each is a burst of noise that runs in a loop and grows softer.
std::vector<float> guitar() {
  std::vector<float> sound(2 * rate);
  std::minstd_rand random;
  int start = 0;
  for (const int loop : {436, 291, 218, 173, 218, 291, 245, 218}) { // 110 Hz to 277 Hz
    std::vector<float> string(loop);
    for (float& point : string)
      point = float(random() % 2001) / 4000 - 0.25f;
    for (int i = start, at = 0; i < std::ssize(sound); ++i, at = (at + 1) % loop) {
      sound[i] += string[at];
      string[at] = 0.498f * (string[at] + string[(at + 1) % loop]);
    }
    start += rate / 4;
  }
  return sound;
}

int main() {
  // A telephone passes the middle of what we hear. Twice the same filter cuts more steeply.
  const auto band = vtr::filter_design::normalized_bandpass(rate, 1200, 0.8);
  if (!band)
    return 1;
  const std::array telephone{*band, *band};

  audio::cascade effect;
  audio::workspace<2, 1> memory;                  // two filters, one channel
  if (!effect.bind(telephone, 1, memory, 1, 2.5)) // all of it, 2.5 times as loud
    return 1;

  auto tune = guitar();
  std::vector<float> called(tune.size());
  if (effect.process(tune, called).why == audio::reason::failed)
    return 1;

  vtr::wav::sound file; // mono, 48000 samples a second
  file.samples = tune;
  file.samples.insert(file.samples.end(), called.begin(), called.end());
  if (const auto saved = vtr::wav::save("telephone.wav", file); !saved)
    return std::printf("telephone.wav: %s\n", describe(saved.error())), 1;
  std::puts("telephone.wav: 4 seconds, the last 2 through the telephone");
}
