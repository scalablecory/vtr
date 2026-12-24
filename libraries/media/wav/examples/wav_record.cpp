// Records stereo at 24 bits, block by block, without knowing how long it will last. The
// microphone is a tone that drifts from left to right.
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/wav/wav.hpp>

namespace audio = vtr::audio_sample;
namespace wav = vtr::wav;

constexpr int rate = 96000;

// Fills one block, left and right in turn; false when the recording is over.
bool record(int block, std::array<float, 1024>& samples) {
  for (int i = 0; i < 512; ++i) {
    const double t = double(block * 512 + i) / rate;
    const double tone = 0.5 * std::sin(2 * std::numbers::pi * 440 * t);
    samples[2 * i] = float(tone * (1 - t));
    samples[2 * i + 1] = float(tone * t);
  }
  return block < 180;
}

int main() {
  std::FILE* file = std::fopen("take.wav", "wb");
  if (!file)
    return 1;

  // guide: record
  const wav::description format{
      .encoding = audio::format::pcm_s24, .channels = 2, .sample_rate = rate};
  std::array<std::byte, 80> header; // the longest there is
  const auto header_size = wav::write_header(format, 0, header);
  if (!header_size || std::fwrite(header.data(), 1, *header_size, file) != *header_size)
    return 1;

  std::uint64_t frames = 0;
  std::array<float, 1024> samples;
  std::array<std::byte, samples.size() * 3> bytes; // three bytes a sample
  for (int block = 0; record(block, samples); ++block) {
    // Refused when the file would pass 4 GiB: the header keeps the length written so far.
    if (!wav::write_header(format, frames + samples.size() / format.channels, header))
      break;
    const auto size = audio::encode(format.encoding, samples, bytes, audio::clipping::hard);
    if (!size || std::fwrite(bytes.data(), 1, *size, file) != *size)
      return 1;
    frames += samples.size() / format.channels;
  }

  // The header again, now with the length.
  if (std::fseek(file, 0, SEEK_SET) != 0 ||
      std::fwrite(header.data(), 1, *header_size, file) != *header_size)
    return 1;
  // guide: end
  if (std::fclose(file) != 0)
    return 1;
  std::printf("take.wav: %.2f seconds, stereo, 24 bits\n", double(frames) / rate);
}
