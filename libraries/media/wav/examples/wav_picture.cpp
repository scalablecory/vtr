// Draws the sound of chime.wav as an SVG picture, on a card of its own, so that it reads the
// same on a light page and on a dark one.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>

int main() {
  const int rate = 48000;
  std::vector<float> sound(2 * rate); // as examples/wav_chime.cpp makes it
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 170\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"14\" fill=\"#24292f\">\n"
            "<rect width=\"610\" height=\"170\" rx=\"8\" fill=\"#f3f4f6\"/>");
  int start = 0;
  const char* name = "CEG";
  for (const double pitch : {523.25, 659.25, 783.99}) {
    for (int i = start; i < std::ssize(sound); ++i) {
      const double t = double(i - start) / rate;
      sound[i] += float(0.3 * std::sin(2 * std::numbers::pi * pitch * t) * std::exp(-4 * t));
    }
    const double x = 24.0 + start / 170.0;
    std::printf("<path d=\"M%.1f 34V146\" stroke=\"#8b949e\" stroke-dasharray=\"3 3\"/>\n"
                "<text x=\"%.1f\" y=\"28\" text-anchor=\"middle\">%c</text>\n",
                x, x, *name++);
    start += 9600;
  }

  // Each step to the right is 170 samples: a line from the lowest to the highest of them.
  std::printf("<path stroke=\"#257de0\" d=\"");
  for (int x = 0; x < std::ssize(sound) / 170; ++x) {
    const auto [low, high] = std::minmax_element(&sound[x * 170], &sound[x * 170] + 170);
    std::printf("M%d.5 %.1fV%.1f", 24 + x, 90.2 - 110 * double(*high), 89.8 - 110 * double(*low));
  }
  std::puts("\"/>\n<text x=\"586\" y=\"152\" text-anchor=\"end\" fill=\"#59636e\" "
            "font-size=\"13\">2 seconds</text>\n</svg>");
}
