// Twice as loud: raw 16-bit sound in on standard input, out on standard output.
//   arecord -t raw -f S16_LE -r 48000 | sample_louder | aplay -t raw -f S16_LE -r 48000
#include <array>
#include <cstdio>
#include <span>
#include <vtr/audio_sample/convert.hpp>

namespace audio = vtr::audio_sample;

int main() {
  // guide: louder
  std::array<std::byte, 4096> bytes;
  std::array<float, bytes.size() / 2> samples;
  while (const auto got = std::fread(bytes.data(), 1, bytes.size(), stdin)) {
    const auto sound = std::span(bytes).first(got);
    const auto count = audio::decode(audio::format::pcm_s16, sound, samples);
    if (!count)
      return 1; // the sound ends inside a sample
    const auto block = std::span(samples).first(*count);
    for (float& sample : block)
      sample *= 2;
    if (!audio::encode(audio::format::pcm_s16, block, sound, audio::clipping::hard) ||
        std::fwrite(sound.data(), 1, sound.size(), stdout) != sound.size())
      return 1;
  }
  // guide: end
  return std::ferror(stdin) || std::fflush(stdout) != 0 ? 1 : 0;
}
