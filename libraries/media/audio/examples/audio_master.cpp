// Makes a recording ready for a film: at 48000 samples a second, as loud as the others, and with
// no peak that would crackle. A quiet talk at 44100, in which somebody claps.
#include <cmath>
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/loudness.hpp>
#include <vtr/audio/rate.hpp>
#include <vtr/audio_sample/sound.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

vtr::audio_sample::sound talk() {
  vtr::audio_sample::sound made(audio::mono(44100), 4);
  for (int i = 0; i < std::ssize(made.samples); ++i) {
    const double t = i / made.rate, word = std::fmod(t, 0.5), clap = std::fmod(t, 1.3);
    made.samples[i] = float(0.05 * std::sin(1200 * t) * (word < 0.35) +
                            0.4 * std::exp(-150 * clap) * std::sin(9000 * clap));
  }
  return made;
}

int main() {
  const auto quiet = talk();
  const auto loudness = audio::loudness_of(quiet);
  if (!loudness)
    return 1;

  const auto say = [](const char* name, const auto& sound) {
    std::printf("%-13s %5.1f LUFS, peak %5.1f dB, %.0f samples a second\n", name,
                audio::loudness_of(sound)->value, audio::true_peak_of(sound).value, sound.rate);
  };
  say("as it was", quiet);

  auto only_gain = quiet, song = quiet;
  // guide: master
  const auto done = audio::apply(song, audio::to_rate(48_kHz), audio::gain(-16_LUFS - *loudness),
                                 audio::limiter{.ceiling = -1_dB});
  // guide: end
  if (!done || !audio::apply(only_gain, audio::gain(-16_LUFS - *loudness)))
    return 1;
  say("only the gain", only_gain);
  say("all three", song);
}
