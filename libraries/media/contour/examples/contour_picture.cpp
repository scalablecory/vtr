// Draws what Contour does at each pitch, for the first program's knobs and for each knob
// turned, as an SVG picture on a card of its own, so that it reads the same on a light page
// and on a dark one.
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/contour/enhancer.hpp>
#include <vtr/filter_design/response.hpp>

// In dB against 1000 Hz, at 48000 samples a second.
double response(double bass_db, double treble_db, double hz) {
  const auto knobs = vtr::contour::knobs_for(48000, bass_db, treble_db);
  const auto all = vtr::contour::prepare(48000, knobs ? *knobs : vtr::contour::controls{});
  if (!all)
    return 0;
  const std::span<const vtr::signal_filter::section_coefficients> filters(*all);
  return vtr::filter_design::response_db(filters, 48000, hz) -
         vtr::filter_design::response_db(filters, 48000, 1000);
}

// 20 Hz to 20 kHz, each octave as wide as the next, and -15 to 12 dB.
double x(double hz) { return 58 + 53 * std::log2(hz / 20); }
double y(double db) { return 130 - 8 * db; }

void draw(const char* style, double bass_db, double treble_db) {
  std::printf("<path fill=\"none\" clip-path=\"url(#plot)\" %s d=\"M", style);
  for (int i = 0; i <= 120; ++i) {
    const double hz = 20 * std::pow(1000, i / 120.0);
    std::printf("%.1f %.1f ", x(hz), y(response(bass_db, treble_db, hz)));
  }
  std::puts("\"/>");
}

int main() {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 300\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#59636e\">\n"
            "<rect width=\"610\" height=\"300\" rx=\"8\" fill=\"#f3f4f6\"/>\n"
            "<clipPath id=\"plot\"><rect x=\"58\" y=\"24\" width=\"530\" height=\"242\"/>"
            "</clipPath>");
  for (const int db : {-12, -6, 0, 6, 12})
    std::printf("<path d=\"M58 %.0fH588\" stroke=\"%s\"/>\n"
                "<text x=\"50\" y=\"%.0f\" text-anchor=\"end\">%s%d dB</text>\n",
                y(db), db ? "#d0d4d9" : "#8b949e", y(db) + 4, db > 0 ? "+" : "", db);
  for (const int hz : {100, 1000, 10000})
    std::printf("<path d=\"M%.0f 24V266\" stroke=\"#d0d4d9\"/>\n"
                "<text x=\"%.0f\" y=\"286\" text-anchor=\"middle\">%d Hz</text>\n",
                x(hz), x(hz), hz);
  for (const double bass : {-10.0, -5.0, 0.0})
    draw("stroke=\"#00b894\" stroke-width=\"1.5\"", bass, 4);
  for (const double treble : {1.0, 2.5, 6.0})
    draw("stroke=\"#f47230\" stroke-width=\"1.5\"", 5, treble);
  draw("stroke=\"#257de0\" stroke-width=\"3\"", 5, 4);
  std::puts("<g fill=\"#24292f\" font-size=\"14\"><text x=\"168\" y=\"224\">the bass knob</text>\n"
            "<text x=\"440\" y=\"160\">the treble knob</text>\n"
            "<text x=\"250\" y=\"74\">as in the first program</text></g>\n</svg>");
}
