// Makes a recording of a voice better: no rumble, even, and a little louder.
#include <chrono>
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
namespace wav = vtr::wav;
using namespace vtr::audio::literals;
using namespace std::chrono_literals;

int main() {
  auto talk = wav::load("talk.wav");
  if (!talk) {
    std::printf("talk.wav: %s\n", describe(talk.error()));
    return 1;
  }

  const auto better = audio::apply(
      *talk, audio::high_pass(80_Hz),
      audio::compressor{.threshold = -24_dB, .ratio = 4, .attack = 5ms}, audio::gain(6_dB));
  if (!better) { // a filter that this recording's sample rate cannot have, for example
    std::printf("talk.wav: %s\n", describe(better.error()));
    return 1;
  }

  if (const auto saved = wav::save("better.wav", *talk); !saved) {
    std::printf("better.wav: %s\n", describe(saved.error()));
    return 1;
  }
  std::printf("better.wav: %.1f seconds\n", talk->seconds());
}
