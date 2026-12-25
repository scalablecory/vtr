// Writes contour.wav for your ears: a drum, a bass and a cymbal, four seconds as they are and
// four with each of three settings, changed while the band plays.
//
//   contour_listen song.wav 60
//
// takes ten seconds of a song of yours instead, from 1:00 on (from the beginning without a
// number), and makes all four parts equally loud.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <span>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/loudness.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/wav/file.hpp>

using vtr::contour::enhancer;
using namespace vtr::audio::literals;

constexpr int rate = 48000, part = 4 * rate; // four seconds of samples

// guide: settings
const struct {
  const char* name;
  double strength;
  enhancer setting;
} parts[]{{"as it is", 0, {}},
          {"a little", 1, {.bass_db = 3, .treble_db = 2}},
          {"a lot", 1, {.bass_db = 5.5, .treble_db = 6}},
          {"a lot, and held", 1, {.bass_db = 5.5, .treble_db = 6, .hold = true}}};
// guide: end

std::vector<float> band() {
  std::vector<float> sound(4 * part);
  std::minstd_rand random;
  double last = 0;
  for (int i = 0; i < std::ssize(sound); ++i) {
    const double t = double(i % part) / rate;
    const double beat = std::fmod(t, 0.5), tick = std::fmod(t, 0.25);
    const double noise = double(random() % 2001) / 1000 - 1;
    const double drum = std::exp(-9 * beat) * std::sin(310 * beat - 25 * std::exp(-30 * beat));
    const double bass = std::sin(6.2832 * (t < 2 ? 55 : 65.4) * t);
    const double chord = std::sin(2764 * t) + std::sin(3484 * t) + std::sin(4142 * t);
    sound[i] = float(0.2 * drum + 0.08 * bass + 0.04 * chord +
                     0.08 * std::exp(-40 * tick) * (noise - last));
    last = noise;
  }
  return sound;
}

int listen_to_the_band() {
  auto sound = band();
  // guide: change
  vtr::audio::chain contour{vtr::audio::mono(rate), enhancer{}};
  for (int n = 0; const auto& [name, strength, setting] : parts) {
    contour.set_strength(strength);
    if (!contour.set(setting))
      return 1;
    const auto now = std::span(sound).subspan(n * part, part);
    contour.process(now);
    std::printf("%2d s: %-16s the highest peak is %.2f\n", 4 * n++, name,
                std::fabs(std::ranges::max(now, {}, [](float x) { return std::fabs(x); })));
  }
  // guide: end
  vtr::wav::sound file; // 48000 samples a second, mono
  file.samples = std::move(sound);
  return vtr::wav::save("contour.wav", file) ? 0 : 1;
}

// The passage that begins at `from` seconds, softly at both ends.
vtr::wav::sound passage(const vtr::wav::sound& song, double from) {
  const std::size_t channels = song.channels, frames = song.frames();
  const auto first = std::min(frames, std::size_t(std::max(0.0, from) * song.rate));
  const auto count = std::min(frames - first, std::size_t(10 * song.rate));
  vtr::wav::sound cut = song;
  cut.samples.assign(song.samples.begin() + std::ptrdiff_t(first * channels),
                     song.samples.begin() + std::ptrdiff_t((first + count) * channels));
  const double fade = 0.05 * song.rate;
  for (std::size_t i = 0; i < cut.samples.size(); ++i) {
    const auto at = double(std::min(i / channels, count - 1 - i / channels));
    cut.samples[i] *= float(std::min(1.0, at / fade));
  }
  return cut;
}

int listen_to(const char* path, double from) {
  const auto song = vtr::wav::load(path);
  if (!song) {
    std::printf("%s: %s\n", path, describe(song.error()));
    return 1;
  }
  // guide: match
  std::vector<vtr::wav::sound> versions;
  std::vector<vtr::audio::lufs> loud;
  auto all = 0_LUFS; // as loud as the softest version, with no peak above -1 dB
  for (const auto& [name, strength, setting] : parts) {
    auto version = passage(*song, from);
    if (strength > 0)
      if (const auto done = vtr::audio::apply(version, setting); !done) {
        std::printf("%s: %s\n", path, describe(done.error()));
        return 1;
      }
    const auto heard = vtr::audio::loudness_of(version);
    if (!heard) {
      std::printf("%s: %s\n", path, describe(heard.error()));
      return 1;
    }
    all = std::min(all, *heard + std::min(0_dB, -1_dB - vtr::audio::true_peak_of(version)));
    loud.push_back(*heard);
    versions.push_back(std::move(version));
  }
  // guide: end
  vtr::wav::sound file = *song;
  file.samples.clear();
  for (std::size_t n = 0; n < versions.size(); ++n) {
    auto& version = versions[n];
    if (!vtr::audio::apply(version, vtr::audio::gain(all - loud[n])))
      return 1;
    const auto now = vtr::audio::loudness_of(version);
    if (!now)
      return 1;
    std::printf("%4.1f s: %-16s %6.1f LUFS, turned by %+.1f dB\n",
                double(file.frames()) / file.rate, parts[n].name, now->value,
                (all - loud[n]).value);
    file.samples.insert(file.samples.end(), version.samples.begin(), version.samples.end());
    file.samples.resize(file.samples.size() + std::size_t(file.rate / 2) * file.channels);
  }
  if (const auto saved = vtr::wav::save("contour.wav", file); !saved) {
    std::printf("contour.wav: %s\n", describe(saved.error()));
    return 1;
  }
  return 0;
}

int main(int count, char** words) {
  if (count < 2)
    return listen_to_the_band();
  return listen_to(words[1], count > 2 ? std::atof(words[2]) : 0);
}
