// Draws the first program's equalizer as an SVG picture, on a card of its own so that it
// reads the same on a light page and on a dark one.
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>
#include <vtr/filter_design/design.hpp>

using namespace vtr::filter_design;

constexpr double rate = 48000;

double response(const section& s, double hz) {
  const auto z = std::polar(1.0, -2 * std::numbers::pi * hz / rate);
  return 20 * std::log10(std::abs((s.b0 + z * (s.b1 + z * s.b2)) / (1.0 + z * (s.a1 + z * s.a2))));
}

// 20 Hz to 20 kHz, each octave as wide as the next, and -9 to 9 dB.
double x(double hz) { return 52 + 53.8 * std::log2(hz / 20); }
double y(double db) { return 120 - 11 * db; }

template <class Curve>
void draw(const char* style, Curve db) {
  std::printf("<path fill=\"none\" %s d=\"M", style);
  for (int i = 0; i <= 120; ++i) {
    const double hz = 20 * std::pow(1000, i / 120.0);
    std::printf("%.1f %.1f ", x(hz), y(db(hz)));
  }
  std::puts("\"/>");
}

int main() {
  const auto rumble = peaking(rate, 100, 0.7, -6), mud = peaking(rate, 350, 1.2, -4),
             consonants = peaking(rate, 3500, 0.9, 5);
  if (!rumble || !mud || !consonants)
    return 1;
  const std::array bands{*rumble, *mud, *consonants};

  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 250\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#59636e\">\n"
            "<rect width=\"610\" height=\"250\" rx=\"8\" fill=\"#f3f4f6\"/>");
  for (const int db : {-6, 0, 6})
    std::printf("<path d=\"M52 %.0fH588\" stroke=\"%s\"/>\n"
                "<text x=\"44\" y=\"%.0f\" text-anchor=\"end\">%s%d dB</text>\n",
                y(db), db ? "#d0d4d9" : "#8b949e", y(db) + 4, db > 0 ? "+" : "", db);
  for (const int hz : {100, 1000, 10000})
    std::printf("<path d=\"M%.0f 21V219\" stroke=\"#d0d4d9\"/>\n"
                "<text x=\"%.0f\" y=\"238\" text-anchor=\"middle\">%d Hz</text>\n",
                x(hz), x(hz), hz);
  for (const auto& band : bands)
    draw("stroke=\"#8b949e\" stroke-width=\"1.5\" stroke-dasharray=\"4 4\"",
         [&](double hz) { return response(band, hz); });
  draw("stroke=\"#257de0\" stroke-width=\"3\"", [&](double hz) {
    double db = 0;
    for (const auto& band : bands)
      db += response(band, hz);
    return db;
  });
  std::printf("<g fill=\"#24292f\" font-size=\"14\" text-anchor=\"middle\">\n"
              "<text x=\"%.0f\" y=\"212\">less rumble</text>\n"
              "<text x=\"%.0f\" y=\"206\">less mud</text>\n"
              "<text x=\"%.0f\" y=\"52\">more consonants</text>\n</g>\n</svg>\n",
              x(70), x(480), x(3500));
}
