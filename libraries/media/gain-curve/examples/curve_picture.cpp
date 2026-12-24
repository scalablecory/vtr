// Draws the first program's three curves as an SVG picture, on a card of its own so that it
// reads the same on a light page and on a dark one.
#include <cstdio>
#include <vtr/gain_curve/compression.hpp>

using namespace vtr::gain_curve;

// From -48 dB to 0 dB, six pixels a dB.
double x(double db) { return 64 + 6 * (db + 48); }
double y(double db) { return 24 - 6 * db; }

void draw(const compression& c, const char* color, const char* name) {
  std::printf("<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"2.5\" points=\"", color);
  double out = 0;
  for (int level = -48; level <= 0; ++level) {
    out = level - reduction(c, level).value_or(0);
    std::printf("%.0f,%.1f ", x(level), y(out));
  }
  std::printf("\"/>\n<text x=\"362\" y=\"%.0f\">%s</text>\n", y(out) + 5, name);
}

int main() {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 480 358\" width=\"480\" "
            "font-family=\"sans-serif\" font-size=\"14\" fill=\"#24292f\">\n"
            "<rect width=\"480\" height=\"358\" rx=\"8\" fill=\"#f3f4f6\"/>");
  for (int db = -48; db <= 0; db += 12)
    std::printf("<path d=\"M%.0f 24V312M64 %.0fH352\" stroke=\"#d0d4d9\"/>\n"
                "<text x=\"%.0f\" y=\"330\" text-anchor=\"middle\" fill=\"#59636e\">%d</text>\n"
                "<text x=\"56\" y=\"%.0f\" text-anchor=\"end\" fill=\"#59636e\">%d</text>\n",
                x(db), y(db), x(db), db, y(db) + 5, db);
  std::puts("<path d=\"M64 312L352 24\" stroke=\"#8b949e\" stroke-dasharray=\"4 4\"/>\n"
            "<text x=\"362\" y=\"29\" fill=\"#59636e\">as it was</text>\n"
            "<text x=\"208\" y=\"348\" text-anchor=\"middle\" fill=\"#59636e\">in, dB</text>\n"
            "<text x=\"16\" y=\"168\" text-anchor=\"middle\" fill=\"#59636e\" "
            "transform=\"rotate(-90 16 168)\">out, dB</text>");
  draw({.threshold_db = -10, .ratio = 50, .knee_db = 0, .range_db = 60}, "#00b894", "limiter");
  draw({.threshold_db = -30, .ratio = 2, .knee_db = 12, .range_db = 60}, "#257de0", "gentle");
  draw({.threshold_db = -24, .ratio = 4, .knee_db = 6, .range_db = 60}, "#f47230", "firm");
  std::puts("</svg>");
}
