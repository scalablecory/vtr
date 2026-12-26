// Twice as loud: raw 16-bit sound in on standard input, out on standard output.
//   arecord -t raw -f S16_LE -r 48000 | sample_louder | aplay -t raw -f S16_LE -r 48000
#include <array>
#include <cstdio>
#include <span>
#include <vtr/audio_sample/convert.hpp>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace audio = vtr::audio_sample;

int main() {
#ifdef _WIN32 // whose pipes are text, with line ends, until the program says otherwise
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  // guide: louder
  std::array<std::byte, 4096> bytes;
  std::array<float, bytes.size() / 2> samples;
  while (const auto got = std::fread(bytes.data(), 1, bytes.size(), stdin)) {
    const auto sound = std::span(bytes).first(got - got % 2); // whole samples
    const auto count = audio::decode(audio::format::pcm_s16, sound, samples);
    if (!count)
      return 1;
    const auto block = std::span(samples).first(*count);
    for (float& sample : block)
      sample *= 2;
    if (!audio::encode(audio::format::pcm_s16, block, sound, audio::clipping::hard) ||
        std::fwrite(sound.data(), 1, sound.size(), stdout) != sound.size())
      return std::perror("writing"), 1;
    if (got % 2 != 0) // `fread` gives less than it was asked for only at the end
      return std::fputs("the sound ends inside a sample\n", stderr), 1;
  }
  // guide: end
  if (std::ferror(stdin))
    return std::perror("reading"), 1;
  if (std::fflush(stdout) != 0)
    return std::perror("writing"), 1;
}
