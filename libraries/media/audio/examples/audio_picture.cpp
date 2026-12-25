// Draws what the first program does to a recording, as an SVG picture on a card of its own,
// so that it reads the same on a light page and on a dark one.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

constexpr double rate = 48000;

// Six words, some of them whispered, over the rumble of a street.
std::vector<float> talk() {
  const double loud[]{0.45, 0.04, 0.07, 0.5, 0.03, 0.2};
  std::vector<float> made(3 * 48000);
  for (std::size_t i = 0; i < made.size(); ++i) {
    const double t = double(i) / rate, word = std::fmod(t, 0.5) / 0.5;
    const double shape = word < 0.8 ? std::pow(std::sin(3.14159 * word / 0.8), 0.5) : 0;
    made[i] = float(loud[i / 24000] * shape * std::sin(6.2832 * 180 * t) +
                    0.1 * std::sin(6.2832 * 11 * t));
  }
  return made;
}

// One line for each hundredth of a second, from the lowest sample to the highest.
void draw(std::span<const float> sound, double middle, const char* color) {
  std::printf("<path stroke=\"%s\" stroke-width=\"1.3\" d=\"", color);
  for (std::size_t n = 0; n * 480 < sound.size(); ++n) {
    const auto [low, high] = std::ranges::minmax(sound.subspan(n * 480, 480));
    std::printf("M%.1f %.1fV%.1f", 20 + 1.9 * double(n), middle - 70 * double(high),
                middle - 70 * double(low) + 0.5);
  }
  std::puts("\"/>");
}

int main() {
  auto sound = talk();
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 240\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#59636e\">\n"
            "<rect width=\"610\" height=\"240\" rx=\"8\" fill=\"#f3f4f6\"/>");
  draw(sound, 75, "#8b949e");
  audio::chain better{
      audio::mono(rate), audio::high_pass(80_Hz),
      audio::compressor{.threshold = -24_dB, .ratio = 4, .attack = audio::duration(0.005)},
      audio::gain(6_dB)};
  better.process(sound);
  draw(sound, 180, "#257de0");
  std::puts("<text x=\"20\" y=\"24\">as it was recorded: a rumble, and words that get lost</text>\n"
            "<text x=\"20\" y=\"228\">after the three effects</text>\n</svg>");
}
