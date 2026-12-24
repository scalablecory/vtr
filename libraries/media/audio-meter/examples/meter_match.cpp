// Makes three recordings equally loud, as far as their peaks allow.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <span>
#include <vector>
#include <vtr/audio_meter/meter.hpp>

namespace audio = vtr::audio_meter;

// guide: match
// What a mono recording measures from its first sample to its last.
std::optional<audio::reading> measure(std::span<const float> sound) {
  audio::channel_state state;
  audio::processor meter;
  if (!meter.bind(1, std::span(&state, 1)))
    return std::nullopt;
  for (std::size_t i = 0; i < sound.size(); ++i)
    if (!meter.process(sound.subspan(i, 1)))
      return std::nullopt; // a sample that is infinite or not a number
  return *meter.read(0);
}

// The factor that brings a recording to an RMS level, or as near as a peak of 0.9 allows.
double factor(const audio::reading& r, double level) {
  if (r.sample_peak == 0)
    return 1; // silence stays silence
  return std::min(level / r.rms, 0.9 / r.sample_peak);
}
// guide: end

int main() {
  const struct {
    const char* name;
    double loudness, clicks;
  } songs[]{{"the loud one", 0.8, 0}, {"the quiet one", 0.05, 0}, {"with a click", 0.05, 0.5}};
  for (const auto& song : songs) {
    std::vector<float> sound(48000);
    for (int i = 0; i < std::ssize(sound); ++i)
      sound[i] = float(song.loudness * std::sin(0.05 * i) + (i == 24000 ? song.clicks : 0));

    const auto before = measure(sound);
    if (!before)
      return 1;
    for (float& sample : sound)
      sample *= float(factor(*before, 0.1));
    const auto after = measure(sound);
    if (!after)
      return 1;
    std::printf("%-14s RMS %5.1f dB, now %5.1f dB; peak now %5.1f dB\n", song.name,
                20 * std::log10(before->rms), 20 * std::log10(after->rms),
                20 * std::log10(after->sample_peak));
  }
}
