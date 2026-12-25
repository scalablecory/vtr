// Sounds that have no loudness, and one with broken samples in it.
#include <cmath>
#include <cstdio>
#include <vtr/audio/loudness.hpp>
#include <vtr/audio_sample/sound.hpp>

namespace audio = vtr::audio;
using vtr::audio_sample::sound;

sound tone(unsigned channels, double rate, double seconds) {
  sound made(audio::layout<8>{rate, channels}, seconds);
  for (std::size_t i = 0; i < made.samples.size(); ++i)
    made.samples[i] = float(0.1 * std::sin(6.2832 * 1000 * double(i / channels) / rate));
  return made;
}

int main() {
  const struct {
    const char* name;
    sound song;
  } songs[]{{"a click", tone(2, 48000, 0.1)},
            {"silence", sound(audio::stereo(48000), 5)},
            {"a film", tone(6, 48000, 5)},
            {"a toy", tone(1, 4000, 5)}};
  // guide: refused
  for (const auto& [name, song] : songs)
    if (const auto heard = audio::loudness_of(song); !heard)
      std::printf("%s: %s\n", name, describe(heard.error()));

  if (const auto film = audio::loudness_of(songs[2].song, audio::surround_5_1(48000)))
    std::printf("the film: %.1f LUFS\n", film->value);
  // guide: end

  // guide: broken
  auto broken = tone(2, 48000, 1);
  broken.samples[1001] = std::nanf("");
  audio::loudness loudness(audio::stereo(48000));
  const std::size_t silenced = loudness.process(broken.samples);
  std::printf("%zu sample was no number, and is silence\n", silenced);
  // guide: end
}
