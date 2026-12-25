// Stores tones that get quieter in 8 bits, plain and with dither, and measures how loud
// each one still is.
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/audio_sample/dither.hpp>

namespace audio = vtr::audio_sample;

constexpr double pitch = 0.0577; // radians a sample

// How loud the tone is in `bytes`, printed in dB.
void print_level(const std::vector<std::byte>& bytes) {
  std::vector<float> sound(bytes.size());
  double a = 0, b = 0;
  if (audio::decode(audio::format::pcm_u8, bytes, sound))
    for (int i = 0; i < std::ssize(sound); ++i) {
      a += sound[i] * std::sin(pitch * i);
      b += sound[i] * std::cos(pitch * i);
    }
  const double loudness = 2 * std::hypot(a, b) / double(sound.size());
  if (loudness > 1e-6)
    std::printf("  %5.0f dB", 20 * std::log10(loudness));
  else
    std::printf("   silence");
}

int main() {
  std::puts(" tone      plain  with dither");
  for (const double db : {-20, -40, -50, -60}) {
    std::vector<float> tone(480000); // ten seconds
    for (int i = 0; i < std::ssize(tone); ++i)
      tone[i] = float(std::pow(10, db / 20) * std::sin(pitch * i));
    // guide: dither
    std::vector<std::byte> plain(tone.size()), dithered(tone.size());
    audio::dither noise; // one for each sound, from its first block to its last
    if (!encode(audio::format::pcm_u8, tone, plain) ||
        !encode(audio::format::pcm_u8, tone, dithered, noise))
      return 1;
    // guide: end
    std::printf("%3.0f dB", db);
    print_level(plain);
    print_level(dithered);
    std::puts("");
  }
}
