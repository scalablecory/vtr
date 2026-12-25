// Draws two loops that put the same clock right, an SVG picture: one knows how fast the clock
// may be steered, the other asks for more and is cut off behind its back.
#include <algorithm>
#include <cstdio>
#include <vtr/servo/clock_steering.hpp>

using namespace vtr;
using timebase::behind, timebase::per_million, timebase::s;

namespace {
constexpr auto most = per_million(500); // the fastest the clock may be steered
constexpr int seconds = 360;

double across(int second) { return 60 + second * 1.25; }
double down(double off) { return 200 - off * 1e3 * 3; } // 3 for a millisecond

void draw(const char* color, servo::clock_steering steer) {
  std::printf("<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"2.5\" points=\"", color);
  double off = -0.040;
  for (int second = 0; second <= seconds; ++second) {
    if (second % 5 == 0)
      std::printf("%.1f,%.1f ", across(second), down(off));
    const auto rate = std::clamp(steer.update(behind(s(-off)), s(1)).fast(), -most, most);
    off += -20e-6 + rate.fraction();
  }
  std::puts("\"/>");
}
} // namespace

int main() {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 560 380\" width=\"560\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#666666\">\n"
            "<rect width=\"560\" height=\"380\" rx=\"8\" fill=\"#ffffff\"/>\n"
            "<text x=\"14\" y=\"24\" fill=\"#191919\">The clock is off by</text>");
  for (const int ms : {40, 20, 0, -20, -40})
    std::printf("<path stroke=\"%s\" d=\"M60 %.0fH510\"/>"
                "<text x=\"52\" y=\"%.0f\" text-anchor=\"end\">%d ms</text>\n",
                ms ? "#e7e7e7" : "#c2c2c2", down(ms * 1e-3), down(ms * 1e-3) + 4, ms);
  for (int minute = 0; minute <= 6; ++minute)
    std::printf("<text x=\"%.0f\" y=\"354\" text-anchor=\"middle\">%d min</text>\n",
                across(minute * 60), minute);

  // guide: limit
  const auto calm = s(30);
  draw("#257de0", servo::clock_steering({.time_constant = calm, .at_most = most})); // it knows
  draw("#f47230", servo::clock_steering({.time_constant = calm, .at_most = per_million(1e6)}));
  // guide: end

  std::puts("<g fill=\"#191919\"><text x=\"186\" y=\"222\">knows the limit</text>\n"
            "<text x=\"262\" y=\"132\">is cut off behind its back</text></g>\n"
            "</svg>");
}
