// Draws the first program's sound as an SVG picture: time to the right, pitch upwards, the
// darker the louder. On a card of its own, so that it reads the same on a light page and on
// a dark one.
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>
#include <random>
#include <vector>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/filter_design/bands.hpp>

namespace audio = vtr::audio_process;

constexpr int rate = 48000, columns = 128, rows = 60, step = 4 * rate / columns;

std::vector<float> guitar() {
  std::vector<float> sound(2 * rate);
  std::minstd_rand random;
  int start = 0;
  for (const int loop : {436, 291, 218, 173, 218, 291, 245, 218}) {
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

// 0 (nothing) to 5 (loud): how much of `hz` there is in the samples from `at` on.
int shade(const std::vector<float>& sound, int at, double hz) {
  const auto turn = std::polar(1.0, -2 * std::numbers::pi * hz / rate);
  std::complex<double> sum = 0, wheel = 1;
  for (int i = 0; i < step; ++i, wheel *= turn)
    sum += wheel * double(sound[at + i]) * std::sin(std::numbers::pi * i / step);
  const double db = 20 * std::log10(std::abs(sum) / step + 1e-9);
  return std::clamp(int((db + 82) / 9), 0, 5);
}

int main() {
  const auto band = vtr::filter_design::normalized_bandpass(rate, 1200, 0.8);
  if (!band)
    return 1;
  const std::array telephone{*band, *band};
  audio::cascade effect;
  std::array<audio::section_state, 2> states;
  std::array<double, 1> scratch;
  if (!effect.bind(telephone, 1, {states, scratch}, 1, 2.5))
    return 1;
  auto tune = guitar();
  std::vector<float> called(tune.size());
  if (effect.process(tune, called).why == audio::reason::failed)
    return 1;
  tune.insert(tune.end(), called.begin(), called.end());

  // 80 Hz at the bottom, 10 kHz at the top, each octave as high as the next.
  const auto pitch = [](double row) { return 80 * std::pow(125, row / rows); };
  std::array<std::array<int, columns>, rows> shades;
  for (int row = 0; row < rows; ++row)
    for (int column = 0; column < columns; ++column)
      shades[row][column] = shade(tune, column * step, pitch(row + 0.5));

  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 300\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#59636e\">\n"
            "<rect width=\"610\" height=\"300\" rx=\"8\" fill=\"#f3f4f6\"/>\n"
            "<g font-size=\"14\" fill=\"#24292f\"><text x=\"72\" y=\"30\">the guitar</text>\n"
            "<text x=\"328\" y=\"30\">through the telephone</text></g>");
  constexpr std::array colors{"", "#d5e5f9", "#a3c6f2", "#5f9fe8", "#257de0", "#0f4c96"};
  for (int color = 1; color <= 5; ++color) {
    std::printf("<path stroke=\"%s\" stroke-width=\"4.1\" d=\"", colors[color]);
    for (int row = 0; row < rows; ++row)
      for (int from = 0, to; from < columns; from = to) {
        to = from + 1;
        if (shades[row][from] != color)
          continue;
        while (to < columns && shades[row][to] == color)
          ++to;
        std::printf("M%d %dH%d", 72 + 4 * from, 282 - 4 * row, 72 + 4 * to);
      }
    std::puts("\"/>");
  }
  for (const int hz : {100, 1000, 10000})
    std::printf("<text x=\"64\" y=\"%.0f\" text-anchor=\"end\">%s</text>\n",
                288 - 4 * rows * std::log(hz / 80.0) / std::log(125),
                hz == 100 ? "100 Hz" : (hz == 1000 ? "1 kHz" : "10 kHz"));
  std::puts("<path d=\"M328 42V284\" stroke=\"#f3f4f6\" stroke-width=\"3\"/>\n</svg>");
}
