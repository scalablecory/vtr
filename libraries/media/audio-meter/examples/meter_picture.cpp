// Draws a piece of music as audio editors do: for each column of pixels one reading, its
// peak light and its RMS level dark. An SVG picture on a card of its own, so that it reads
// the same on a light page and on a dark one.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio_meter/meter.hpp>

namespace audio = vtr::audio_meter;

constexpr int columns = 560, per_column = 300; // 7 seconds at 24000 samples a second

// A drum twice a second under three chords that swell and die away.
float music(int i) {
  const double t = i / 24000.0, beat = std::fmod(t, 0.5), chord = std::fmod(t, 7.0 / 3);
  const double drum =
      std::exp(-9 * beat) * std::sin(330 * beat + 25 * (1 - std::exp(-30 * beat)));
  const double swell = std::pow(std::sin(chord * 1.346), 2);
  const double strings =
      std::sin(1382 * t) + std::sin(1742 * t) + std::sin(2071 * t) + std::sin(690 * t);
  return float(0.55 * drum + 0.11 * swell * strings);
}

int main() {
  std::array<audio::channel_state, 1> channel;
  audio::processor meter;
  std::array<audio::reading, columns> readings;
  if (!meter.bind(1, channel))
    return 1;
  for (int x = 0; x < columns; ++x) {
    meter.reset();
    for (int i = x * per_column; i < (x + 1) * per_column; ++i)
      if (const float sample = music(i); !meter.process(std::span(&sample, 1)))
        return 1;
    readings[x] = *meter.read(0);
  }

  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 214\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"14\" fill=\"#24292f\">\n"
            "<rect width=\"610\" height=\"214\" rx=\"8\" fill=\"#f3f4f6\"/>");
  for (const bool loudness : {false, true}) {
    std::printf("<path stroke=\"%s\" d=\"", loudness ? "#257de0" : "#9cc3f0");
    for (int x = 0; x < columns; ++x) {
      const double half = 82 * (loudness ? readings[x].rms : readings[x].sample_peak);
      std::printf("M%d.5 %.1fV%.1f", 24 + x, 120 - half, 120 + half);
    }
    std::puts("\"/>");
  }
  std::puts("<path d=\"M416 24h22\" stroke=\"#9cc3f0\" stroke-width=\"6\"/>\n"
            "<text x=\"446\" y=\"29\">peak</text>\n"
            "<path d=\"M512 24h22\" stroke=\"#257de0\" stroke-width=\"6\"/>\n"
            "<text x=\"542\" y=\"29\">RMS</text>\n"
            "</svg>");
}
