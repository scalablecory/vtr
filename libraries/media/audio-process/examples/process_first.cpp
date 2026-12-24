// Writes telephone.wav: a guitar plays a tune, and plays it again through a telephone.
#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <span>
#include <vector>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/filter_design/bands.hpp>
#include <vtr/wav/wav.hpp>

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

bool save(const char* name, std::span<const float> sound) {
  const vtr::wav::description format{.channels = 1, .sample_rate = rate};
  const auto header = vtr::wav::header_bytes(format);
  std::vector<std::byte> bytes(header + sound.size() * format.frame_bytes());
  if (!vtr::wav::write_header(format, sound.size(), bytes) ||
      !vtr::audio_sample::encode(format.encoding, sound, std::span(bytes).subspan(header),
                                 vtr::audio_sample::clipping::hard))
    return false;
  std::FILE* file = std::fopen(name, "wb");
  const bool written = file && std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  return file && std::fclose(file) == 0 && written;
}

int main() {
  // A telephone passes the middle of what we hear. Twice the same filter cuts more steeply.
  const auto band = vtr::filter_design::normalized_bandpass(rate, 1200, 0.8);
  if (!band)
    return 1;
  const std::array telephone{*band, *band};

  audio::cascade effect;
  std::array<audio::section_state, 2> states;                // one for each filter and channel
  std::array<double, 1> scratch;                             // one for each channel
  if (!effect.bind(telephone, 1, {states, scratch}, 1, 2.5)) // all of it, 2.5 times as loud
    return 1;

  auto tune = guitar();
  std::vector<float> called(tune.size());
  if (effect.process(tune, called).why == audio::reason::failed)
    return 1;
  tune.insert(tune.end(), called.begin(), called.end());
  if (!save("telephone.wav", tune))
    return 1;
  std::puts("telephone.wav: 4 seconds, the last 2 through the telephone");
}
