// Tells what a WAV file holds, how long it plays and how loud it gets, in buffers of 20 KiB
// however long the file is.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/wav/wav.hpp>

namespace audio = vtr::audio_sample;
namespace wav = vtr::wav;

// guide: why
const char* why(wav::error e) {
  switch (e) {
  case wav::error::signature:
    return "not a WAV file";
  case wav::error::unsupported:
    return "a WAV this program cannot play (compressed, perhaps)";
  case wav::error::truncated:
    return "the file ends too early";
  default:
    return "a damaged WAV file";
  }
}
// guide: end

int main(int argc, char** argv) {
  std::FILE* file = argc == 2 ? std::fopen(argv[1], "rb") : nullptr;
  if (!file) {
    std::puts("usage: wav_meter FILE");
    return 1;
  }

  // guide: header
  wav::reader reader;
  std::array<std::byte, 4096> bytes;
  while (!reader.ready()) {
    const auto got = std::fread(bytes.data(), 1, reader.window(), file);
    const auto used = reader.feed(std::span(bytes).first(got));
    if (!used || got == 0) {
      std::printf("cannot read it: %s\n", why(used ? wav::error::truncated : used.error()));
      return 1;
    }
  }
  const wav::description format = reader.info();
  // guide: end
  const auto frames = reader.data_bytes() / format.frame_bytes();
  std::printf("%u channel(s), %u Hz, %zu bits, %.2f seconds\n", unsigned{format.channels},
              unsigned{format.sample_rate}, 8 * audio::bytes_per_sample(format.encoding),
              double(frames) / format.sample_rate);

  // guide: samples
  std::array<float, bytes.size()> samples;
  const auto sample_bytes = audio::bytes_per_sample(format.encoding);
  const auto block = bytes.size() / sample_bytes * sample_bytes; // whole samples only
  float peak = 0;
  for (std::size_t left = reader.data_bytes(); left > 0;) {
    const auto got = std::fread(bytes.data(), 1, std::min(left, block), file);
    const auto count = audio::decode(format.encoding, std::span(bytes).first(got), samples);
    if (!count || got == 0) {
      std::puts("cannot read it: the sound is cut short or damaged");
      return 1;
    }
    for (const float sample : std::span(samples).first(*count))
      peak = std::max(peak, std::fabs(sample));
    left -= got;
  }
  // guide: end
  if (peak > 0)
    std::printf("peak %.1f dB\n", 20 * std::log10(double{peak}));
  else
    std::puts("silence");
  std::fclose(file);
}
