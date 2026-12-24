// Draws the first program's heartbeat before and after the filter, as an SVG picture on a
// card of its own, so that it reads the same on a light page and on a dark one.
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>
#include <vtr/signal_filter/section.hpp>

using namespace vtr::signal_filter;

double heart(double t) {
  const auto wave = [t = std::fmod(t, 0.8)](double height, double at, double width) {
    return height * std::exp(-std::pow((t - at) / width, 2));
  };
  return wave(0.12, 0.15, 0.03) + wave(1, 0.32, 0.012) - wave(0.2, 0.35, 0.012) +
         wave(0.25, 0.55, 0.05);
}

void draw(const char* name, const char* color, int middle, const std::vector<double>& signal) {
  std::printf("<text x=\"24\" y=\"%d\">%s</text>\n"
              "<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"1.8\" points=\"",
              middle - 92, name, color);
  for (int i = 0; i < std::ssize(signal); ++i)
    std::printf("%.1f,%.1f ", 24 + i * 0.7, middle - 56 * signal[i]);
  std::puts("\"/>");
}

int main() {
  const section_coefficients notch{0.940809, -1.522261, 0.940809, -1.522261, 0.881619};
  section_state state;
  std::vector<double> before, after;
  for (int i = 0; i < 1300; ++i) {
    const double t = i / 500.0;
    const double picked_up = heart(t) + 0.5 * std::sin(2 * std::numbers::pi * 50 * t);
    const auto clean = advance(notch, state, picked_up);
    if (!clean)
      return 1;
    if (i < 500) // the first second, while the filter settles
      continue;
    before.push_back(picked_up);
    after.push_back(*clean);
  }
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 300\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"14\" fill=\"#24292f\">\n"
            "<rect width=\"610\" height=\"300\" rx=\"8\" fill=\"#f3f4f6\"/>");
  draw("what the electrode picks up", "#f47230", 122, before);
  draw("after one section", "#257de0", 268, after);
  std::puts("</svg>");
}
