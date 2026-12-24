// Draws the first program's bass line before and after, and how far the band was turned down
// meanwhile. An SVG picture on a card of its own, so that it reads the same on a light page
// and on a dark one.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <span>
#include <vector>
#include <vtr/audio_dynamics/band.hpp>

namespace dynamics = vtr::audio_dynamics;

constexpr int rate = 48000, columns = 560, per_column = 4 * rate / columns;

// One column of a waveform: from its lowest sample to its highest.
struct extent {
  double low = 0, high = 0;
  void add(double sample) {
    low = std::min(low, sample);
    high = std::max(high, sample);
  }
};

void draw(const char* name, const char* color, int middle, const std::vector<extent>& wave) {
  std::printf("<text x=\"24\" y=\"%d\">%s</text>\n<path stroke=\"%s\" d=\"", middle - 50, name,
              color);
  for (int x = 0; x < std::ssize(wave); ++x)
    std::printf("M%d.5 %.1fV%.1f", 24 + x, middle - 58 * wave[x].high, middle - 58 * wave[x].low);
  std::puts("\"/>");
}

int main() {
  dynamics::config settings;
  settings.frequency_hz = 73;
  settings.q = 1.5;
  settings.amount = 1;
  settings.curve = {.threshold_db = -24, .ratio = 10, .range_db = 18};
  settings.fast_seconds = 0.01;
  settings.body_seconds = 0.03;
  settings.engage_seconds = 0.005;
  settings.recover_seconds = 0.05;
  const auto plan = dynamics::prepare(rate, settings);
  std::array<vtr::signal_filter::section_state, 1> filter;
  std::array<dynamics::group_state, 1> control;
  std::array<dynamics::group_geometry, 1> link;
  std::array<double, 1> bands, energy;
  dynamics::processor band;
  if (!plan || !band.bind(*plan, {.channels = 1}, {filter, control, link, bands, energy}))
    return 1;

  std::vector<extent> before(columns), after(columns);
  std::vector<double> gain(columns);
  int now = 0;
  for (const auto& [hz, loudness] : {std::array{55.0, 0.15},
                                     {73.4, 0.6},
                                     {82.4, 0.15},
                                     {98.0, 0.15},
                                     {73.4, 0.6},
                                     {55.0, 0.15},
                                     {98.0, 0.15},
                                     {41.2, 0.15}})
    for (int i = 0; i < rate / 2; ++i, ++now) {
      const double turn = 2 * std::numbers::pi * hz * i / rate;
      double sample =
          loudness * (std::sin(turn) + 0.3 * std::sin(2 * turn)) * std::exp(-3.0 * i / rate);
      const int x = std::min(now / per_column, columns - 1);
      before[x].add(sample);
      if (!band.process(std::span(&sample, 1)))
        return 1;
      after[x].add(sample);
      gain[x] = control[0].gain_db;
    }

  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 336\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"14\" fill=\"#24292f\">\n"
            "<rect width=\"610\" height=\"336\" rx=\"8\" fill=\"#f3f4f6\"/>");
  draw("the bass line, two notes booming", "#a8b1ba", 78, before);
  draw("after", "#257de0", 196, after);
  std::puts("<text x=\"24\" y=\"262\">the band at 73 Hz, turned down</text>\n"
            "<path d=\"M24 276H584M24 312H584\" stroke=\"#d0d4d9\"/>\n"
            "<g font-size=\"12\" fill=\"#59636e\" text-anchor=\"end\">"
            "<text x=\"584\" y=\"271\">0 dB</text><text x=\"584\" y=\"326\">-12 dB</text></g>\n"
            "<polyline fill=\"none\" stroke=\"#f47230\" stroke-width=\"2\" points=\"");
  for (int x = 0; x < columns; x += 2)
    std::printf("%d,%.1f ", 24 + x, 276 - 3 * gain[x]);
  std::puts("\"/>\n</svg>");
}
