// Draws the sharpest click there is, one sample of 44100 a second, after it has been taken to
// 48000 and, for the eye, to 705600: it swings before and after itself, at the edge of what the
// rate can hold. An SVG picture on a card of its own.
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/signal_resample/resampler.hpp>

constexpr int click = 200;   // the sample that is 1
constexpr double wide = 540; // pixels for a millisecond
std::vector<float> sound(400), out(12000);

// The click at another rate: `draw(x, y)` for each sample within half a millisecond of it.
template <class Draw>
void at(double rate, Draw draw) {
  vtr::signal_resample::resampler<1> converter(44100, rate);
  const int given = int(converter.process(sound, out).given);
  for (int i = 0; i < given; ++i)
    if (const double ms = 1000 * (i / rate - click / 44100.0); std::fabs(ms) < 0.54)
      draw(320 + wide * ms, 160 - 120 * double(out[i]));
}

int main() {
  sound[click] = 1;
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 640 250\" width=\"640\" "
            "font-family=\"sans-serif\" font-size=\"14\" fill=\"#24292f\">\n"
            "<rect width=\"640\" height=\"250\" rx=\"8\" fill=\"#f3f4f6\"/>\n"
            "<path d=\"M24 160H616\" stroke=\"#c6cbd1\"/>");
  std::printf("<path fill=\"none\" stroke=\"#9cc3f0\" stroke-width=\"2\" d=\"");
  char go = 'M';
  at(16 * 44100, [&](double x, double y) {
    std::printf("%c%.1f %.1f", go, x, y);
    go = 'L';
  });
  std::puts("\"/>");
  at(48000, [](double x, double y) {
    std::printf("<circle cx=\"%.1f\" cy=\"%.1f\" r=\"3.5\" fill=\"#257de0\"/>\n", x, y);
  });
  std::printf("<text x=\"%.0f\" y=\"232\" text-anchor=\"middle\">0.4 ms before</text>\n"
              "<text x=\"320\" y=\"232\" text-anchor=\"middle\">the click</text>\n"
              "<text x=\"%.0f\" y=\"232\" text-anchor=\"middle\">0.4 ms after</text>\n",
              320 - wide * 0.4, 320 + wide * 0.4);
  std::puts("</svg>");
}
