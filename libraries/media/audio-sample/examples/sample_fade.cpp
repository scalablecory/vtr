// Stores tones that get quieter in 8 bits, plain and with dither, and measures how loud
// each one still is.
#include <cmath>
#include <cstdio>
#include <optional>
#include <random>
#include <vector>
#include <vtr/audio_sample/convert.hpp>

namespace audio = vtr::audio_sample;

// guide: dither
// 8-bit sound in which a quiet passage stays audible: random noise of up to one step either
// way, added before rounding.
std::optional<std::vector<std::byte>> eight_bits(std::vector<float> sound) {
  static std::minstd_rand random;
  std::uniform_real_distribution<float> half_step(-0.5f / 128, 0.5f / 128);
  for (float& sample : sound)
    sample += half_step(random) + half_step(random);
  std::vector<std::byte> bytes(sound.size());
  if (!audio::encode(audio::format::pcm_u8, sound, bytes, audio::clipping::hard))
    return std::nullopt;
  return bytes;
}
// guide: end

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
    std::vector<std::byte> plain(tone.size());
    const auto dithered = eight_bits(tone);
    if (!dithered || !audio::encode(audio::format::pcm_u8, tone, plain))
      return 1;
    std::printf("%3.0f dB", db);
    print_level(plain);
    print_level(*dithered);
    std::puts("");
  }
}
