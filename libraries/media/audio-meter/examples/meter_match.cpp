// Brings two songs to -16 LUFS, so that nobody reaches for the volume between them, unless
// that would push a peak over -1 dB.
#include <algorithm>
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/loudness.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

int main() {
  const struct {
    const char *from, *to;
  } songs[]{{"first.wav", "first-even.wav"}, {"second.wav", "second-even.wav"}};
  for (const auto& [from, to] : songs) {
    auto song = vtr::wav::load(from);
    if (!song) {
      std::printf("%s: %s\n", from, describe(song.error()));
      return 1;
    }
    // guide: match
    const auto loudness = audio::loudness_of(*song);
    if (!loudness) { // it is too short, for example
      std::printf("%s: %s\n", from, describe(loudness.error()));
      continue;
    }
    const audio::decibels peak = audio::true_peak_of(*song);
    const audio::decibels change = std::min(-16_LUFS - *loudness, -1_dB - peak);
    // guide: end
    if (const auto done = audio::apply(*song, audio::gain(change)); !done) {
      std::printf("%s: %s\n", from, describe(done.error()));
      return 1;
    }
    std::printf("%s: %.1f LUFS, peak %.1f dB, changed by %.1f dB\n", from, loudness->value,
                peak.value, change.value);
    if (const auto saved = vtr::wav::save(to, *song); !saved) {
      std::printf("%s: %s\n", to, describe(saved.error()));
      return 1;
    }
  }
}
