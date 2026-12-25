// What Contour refuses, and a knob that is turned too far.
#include <cmath>
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/contour/enhancer.hpp>

namespace audio = vtr::audio;
using vtr::contour::enhancer;

int main() {
  const auto show = [](const char* what, const auto& chain) {
    std::printf("%s: %s\n", what, chain ? "fine" : describe(chain.error()));
  };
  const vtr::audio_sample::sound disc(audio::stereo(44100), 1), phone(audio::mono(8000), 1);
  // guide: settings
  show("music from a disc", audio::chain_for(disc, enhancer{}));
  show("100 dB of bass", audio::chain_for(disc, enhancer{.bass_db = 100})); // at its stop
  show("no number", audio::chain_for(disc, enhancer{.bass_db = NAN}));
  show("a telephone", audio::chain_for(phone, enhancer{}));
  // guide: end
}
