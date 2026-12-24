// Finds the moment from which a machine draws a little more power than before, although every
// reading looks as readings did all along, and draws it, an SVG picture.
#include <cstdint>
#include <cstdio>
#include <random>
#include <vtr/robust/change.hpp>

namespace robust = vtr::robust;

namespace {
constexpr double usual = 400, spread = 10; // watts, from a good week
constexpr int readings = 400, trouble = 300;

double across(double index) { return 60 + index * 1.15; }
double down(double watts) { return 170 - (watts - usual) * 3; }
} // namespace

int main() {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 560 320\" width=\"560\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#666666\">\n"
            "<rect width=\"560\" height=\"320\" rx=\"8\" fill=\"#ffffff\"/>\n"
            "<text x=\"14\" y=\"24\" fill=\"#191919\">The machine draws</text>");
  for (const int watts : {370, 385, 400, 415, 430})
    std::printf("<path stroke=\"#e7e7e7\" d=\"M60 %.0fH540\"/>"
                "<text x=\"52\" y=\"%.0f\" text-anchor=\"end\">%d W</text>\n",
                down(watts), down(watts) + 4, watts);
  for (int i = 0; i <= readings; i += 100)
    std::printf("<text x=\"%.0f\" y=\"300\" text-anchor=\"middle\">%d min</text>\n", across(i), i);

  std::mt19937 noise(4);
  const auto reading = [&](int minute) { // from minute 300 on, 12 W more
    double sum = 0;
    for (int i = 0; i < 12; ++i)
      sum += double(noise()) / 4294967296.0 - 0.5;
    return usual + spread * sum + (minute < trouble ? 0 : 12);
  };

  // guide: creep
  robust::cusum creep(0.5, 8); // ignore half a spread; call when the rest makes 8 spreads
  for (std::uint64_t minute = 0; minute < readings; ++minute) {
    const double watts = reading(int(minute));
    std::printf("<circle cx=\"%.1f\" cy=\"%.1f\" r=\"2\" fill=\"#257de0\"/>\n",
                across(double(minute)), down(watts));
    if (const auto alarm = creep.add((watts - usual) / spread, minute); alarm.direction != 0) {
      std::printf("<path stroke=\"#f47230\" stroke-width=\"2.5\" d=\"M%.1f 50V276\"/>"
                  "<text x=\"%.1f\" y=\"44\" text-anchor=\"middle\" fill=\"#191919\">minute %d: "
                  "%+.0f W since minute %d</text>\n",
                  across(double(minute)), across(double(minute)), int(minute), alarm.shift * spread,
                  int(alarm.onset));
      break;
    }
  }
  // guide: end
  std::puts("</svg>");
}
