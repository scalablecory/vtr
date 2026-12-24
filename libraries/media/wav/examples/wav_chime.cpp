// Writes chime.wav: three bell notes, ready to play.
#include <cmath>
#include <cstdio>
#include <numbers>
#include <span>
#include <vector>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/wav/wav.hpp>

int main() {
  const vtr::wav::description format{.channels = 1, .sample_rate = 48000};

  std::vector<float> sound(2 * format.sample_rate); // two seconds, silent
  int start = 0;
  for (const double pitch : {523.25, 659.25, 783.99}) { // C, E, G
    for (int i = start; i < std::ssize(sound); ++i) {
      const double t = double(i - start) / format.sample_rate;
      const double bell = std::sin(2 * std::numbers::pi * pitch * t) * std::exp(-4 * t);
      sound[i] += float(0.3 * bell);
    }
    start += 9600; // the next note, 0.2 seconds later
  }

  const auto header = vtr::wav::header_bytes(format);
  std::vector<std::byte> bytes(header + sound.size() * format.frame_bytes());
  if (!vtr::wav::write_header(format, sound.size(), bytes) ||
      !vtr::audio_sample::encode(format.encoding, sound, std::span(bytes).subspan(header)))
    return 1;

  std::FILE* file = std::fopen("chime.wav", "wb");
  if (!file)
    return 1;
  const auto written = std::fwrite(bytes.data(), 1, bytes.size(), file);
  if (std::fclose(file) != 0 || written != bytes.size())
    return 1;
  std::printf("chime.wav: 2 seconds, %zu bytes\n", written);
}
