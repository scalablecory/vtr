// A fuzz box for a guitar: a stage of our own behind the library's filters. It writes
// fuzz.wav, and tells what the box adds to a pure tone.
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <expected>
#include <numbers>
#include <random>
#include <span>
#include <vector>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/filter_design/design.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio_process;

constexpr int rate = 48000;

// guide: fuzz
// Presses each sample against a soft ceiling. `drive` is how hard.
struct fuzz {
  double drive = 1;

  std::expected<void, audio::fault> process(std::span<double> frame) noexcept {
    for (double& sample : frame)
      sample = std::tanh(drive * sample);
    return {};
  }
  bool valid(std::size_t) const noexcept { return drive > 0; } // for any number of channels
  void reset() noexcept {}                                     // it remembers nothing
  bool aliases(const void*, std::size_t) const noexcept { return false; } // and borrows nothing
};
// guide: end

// Two strings, a fifth apart, three times.
std::vector<float> guitar() {
  std::vector<float> sound(3 * rate);
  std::minstd_rand random;
  for (int beat = 0; beat < 3; ++beat)
    for (const int length : {436, 291}) {
      const int loop = beat == 1 ? length * 5 / 6 : length;
      std::vector<float> string(loop);
      for (float& point : string)
        point = float(random() % 2001) / 4000 - 0.25f;
      for (int i = beat * rate, at = 0; i < (beat + 1) * rate; ++i, at = (at + 1) % loop) {
        sound[i] += string[at];
        string[at] = 0.4995f * (string[at] + string[(at + 1) % loop]);
      }
    }
  return sound;
}

int main() {
  const auto middle = vtr::filter_design::peaking(rate, 700, 0.8, 9);
  if (!middle)
    return 1;
  // guide: bind
  audio::basic_cascade<fuzz> box;
  audio::workspace<1, 1> memory;
  const double mix = 0.85, volume = 0.5; // 15 % of the guitar stays as it was
  if (!box.bind({&*middle, 1}, 1, memory, mix, volume, fuzz{.drive = 8}))
    return 1;
  // guide: end

  vtr::wav::sound sound; // mono, 48000 samples a second
  sound.samples = guitar();
  if (box.process(sound.samples, sound.samples).why == audio::reason::failed)
    return 1;
  if (const auto saved = vtr::wav::save("fuzz.wav", sound); !saved)
    return std::printf("fuzz.wav: %s\n", describe(saved.error())), 1;
  std::puts("fuzz.wav: 3 seconds, three chords");

  box.reset();
  std::vector<float> tone(rate);
  for (int i = 0; i < rate; ++i)
    tone[i] = float(0.25 * std::sin(2 * std::numbers::pi * 110 * i / rate));
  if (box.process(tone, tone).why == audio::reason::failed)
    return 1;
  std::puts("a pure tone of 110 Hz comes out as");
  double first = 0;
  for (const int hz : {110, 220, 330, 440, 550, 770}) {
    std::complex<double> sum = 0;
    for (int i = rate / 2; i < rate; ++i)
      sum += double(tone[i]) * std::polar(1.0, 2 * std::numbers::pi * hz * i / rate);
    if (hz == 110)
      first = std::abs(sum);
    std::printf("%5d Hz %4.0f %%\n", hz, 100 * std::abs(sum) / first);
  }
}
