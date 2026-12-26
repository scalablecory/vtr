// Leaves a clock alone for a week after a week of comparisons, and draws how far off it would
// be: once kept at the rate it had, and once corrected for the temperature, an SVG picture.
// Reads the lines of oscillator_first.cpp, for two weeks.
#include <cstdio>
#include <string>
#include <vtr/oscillator/crystal.hpp>

using namespace vtr;

namespace {
constexpr double day = 86400;

double across(double t) { return 60 + (t / day - 7) * 62; }
double down(double seconds) { return 90 - seconds * 50; }

struct curve {
  std::string points;
  void add(double t, double seconds) {
    char text[40];
    std::snprintf(text, sizeof text, "%.1f,%.1f ", across(t), down(seconds));
    points += text;
  }
};
} // namespace

int main() {
  curve steady, corrected;
  double at_last = 0;

  // guide: alone
  oscillator::crystal clock({.kind = oscillator::watch_crystal, .compared_to = timebase::ms(1)});
  double start = 0, rate = 0;                 // the first week's average
  double last = 0, by_rate = 0, by_model = 0; // how far ahead we take the clock to be, in s

  for (double now, off, celsius; std::scanf("%lf %lf %lf", &now, &off, &celsius) == 3;) {
    if (now <= 7 * day) {
      clock.compare({.at = timebase::s(now),
                     .offset = timebase::ahead(timebase::s(off)),
                     .celsius = celsius});
      start = now == 0 ? off : start;
      rate = now > 0 ? (off - start) / now : 0;
      by_rate = by_model = off;
    } else { // the better clock is gone; `off` is only for the picture
      const auto runs = clock.predict(timebase::s(now), celsius).rate;
      by_rate += rate * (now - last);
      by_model += runs.gained_in(timebase::s(now - last)).ahead().seconds();
      steady.add(now, off - by_rate);
      corrected.add(now, off - by_model);
      at_last = off - by_model;
    }
    last = now;
  }
  // guide: end
  if (!std::feof(stdin) || last <= 7 * day)
    return std::fputs("this needs three numbers a line, for two weeks\n", stderr), 1;

  std::puts(
      "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 560 380\" width=\"560\" "
      "font-family=\"sans-serif\" font-size=\"13\" fill=\"#666666\">\n"
      "<rect width=\"560\" height=\"380\" rx=\"8\" fill=\"#ffffff\"/>\n"
      "<text x=\"14\" y=\"24\" fill=\"#191919\">Alone for a week, the clock is off by</text>");
  for (int s = 0; s >= -5; --s)
    std::printf("<path stroke=\"%s\" d=\"M60 %.0fH494\"/>"
                "<text x=\"52\" y=\"%.0f\" text-anchor=\"end\">%d s</text>\n",
                s ? "#e7e7e7" : "#c2c2c2", down(s), down(s) + 4, s);
  for (int d = 0; d <= 7; ++d)
    std::printf("<text x=\"%.0f\" y=\"364\" text-anchor=\"middle\">%s%d</text>\n",
                across((d + 7) * day), d ? "" : "day ", d);
  for (const auto& [color, line] :
       {std::pair("#f47230", &steady), std::pair("#257de0", &corrected)})
    std::printf("<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"2.5\" points=\"%s\"/>\n",
                color, line->points.c_str());
  std::printf("<g fill=\"#191919\"><text x=\"300\" y=\"80\">corrected for the temperature: "
              "%.0f ms</text>\n"
              "<text x=\"150\" y=\"250\">kept at last week's rate</text></g>\n</svg>\n",
              at_last * 1e3);
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the picture"), 1;
}
