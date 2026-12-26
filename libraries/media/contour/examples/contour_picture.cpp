// Draws what Contour does at each pitch as its bass knob turns, and with the treble up, as an
// SVG picture on a card of its own, so that it reads the same on a light page and on a dark one.
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/contour/enhancer.hpp>
#include <vtr/filter_design/response.hpp>

// 15 Hz to 20 kHz, each octave as wide as the next, and -4 to 16 dB.
double x(double hz) { return 58 + 51 * std::log2(hz / 15); }
double y(double db) { return 218 - 12 * db; }

void draw(const char* style, vtr::contour::controls knobs) {
  const auto filters = vtr::contour::prepare(48000, knobs);
  if (!filters)
    return;
  std::printf("<path fill=\"none\" clip-path=\"url(#plot)\" %s d=\"M", style);
  for (int i = 0; i <= 120; ++i) {
    const double hz = 15 * std::pow(20000 / 15.0, i / 120.0);
    std::printf("%.1f %.1f ", x(hz),
                y(vtr::filter_design::response_db(std::span(*filters), 48000, hz)));
  }
  std::puts("\"/>");
}

int main() {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 300\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#59636e\">\n"
            "<rect width=\"610\" height=\"300\" rx=\"8\" fill=\"#f3f4f6\"/>\n"
            "<clipPath id=\"plot\"><rect x=\"58\" y=\"24\" width=\"530\" height=\"242\"/>"
            "</clipPath>");
  for (const int db : {0, 5, 10, 15})
    std::printf("<path d=\"M58 %.0fH588\" stroke=\"%s\"/>\n"
                "<text x=\"50\" y=\"%.0f\" text-anchor=\"end\">%s%d dB</text>\n",
                y(db), db ? "#d0d4d9" : "#8b949e", y(db) + 4, db > 0 ? "+" : "", db);
  for (const int hz : {20, 100, 1000, 10000})
    std::printf("<path d=\"M%.0f 24V266\" stroke=\"#d0d4d9\"/>\n"
                "<text x=\"%.0f\" y=\"286\" text-anchor=\"middle\">%d Hz</text>\n",
                x(hz), x(hz), hz);
  for (const double bass : {0.2, 0.4})
    draw("stroke=\"#8b949e\" stroke-width=\"1.5\"", {.bass = bass});
  draw("stroke=\"#257de0\" stroke-width=\"1.5\" stroke-dasharray=\"5 4\"", {.treble = 1});
  draw("stroke=\"#d9a300\" stroke-width=\"3\"", {.bass = 0.6});
  draw("stroke=\"#f47230\" stroke-width=\"3\"", {.bass = 0.8});
  draw("stroke=\"#d22d3a\" stroke-width=\"3\"", {.bass = 1});
  std::puts("<g font-size=\"14\"><text x=\"196\" y=\"58\" fill=\"#d22d3a\">red</text>\n"
            "<text x=\"226\" y=\"58\" fill=\"#c4500f\">orange</text>\n"
            "<text x=\"278\" y=\"58\" fill=\"#8a6800\">yellow</text>\n"
            "<text x=\"330\" y=\"58\">and 0.4 and 0.2 below them</text>\n"
            "<text x=\"385\" y=\"110\" fill=\"#1b62b3\">the treble knob at 1</text></g>\n"
            "</svg>");
}
