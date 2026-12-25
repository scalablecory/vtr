// Writes contour.wav for your ears: a drum, a bass and a cymbal, four seconds as they are and
// four with each of three settings, changed while the band plays.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <span>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/wav/file.hpp>

using vtr::contour::enhancer;

constexpr int rate = 48000, part = 4 * rate; // four seconds of samples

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

int main() {
  auto sound = band();
  // guide: change
  const struct {
    const char* name;
    double strength;
    enhancer setting;
  } parts[]{{"as it is", 0, {}},
            {"a little", 1, {.bass_db = 3, .treble_db = 2}},
            {"a lot", 1, {.bass_db = 5.5, .treble_db = 6}},
            {"a lot, and held", 1, {.bass_db = 5.5, .treble_db = 6, .hold = true}}};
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
