// Tests a program that keeps a clock right by GPS against three hours without GPS, and draws the
// day, an SVG picture.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/servo/clock_steering.hpp>

namespace clocksim = vtr::clocksim;
namespace servo = vtr::servo;
namespace timebase = vtr::timebase;

namespace {
double across(std::int64_t second) { return 60 + double(second) / 3600 * 38; }
double down(double seconds) { return 180 - seconds * 1e6 * 12; }
} // namespace

int main() {
  std::string line;
  const auto draw = [&](std::int64_t second, double seconds) {
    char text[40];
    std::snprintf(text, sizeof text, "%.1f,%.1f ", across(second), down(seconds));
    line += second % 120 == 0 ? text : "";
  };

  // guide: outage
  const clocksim::quartz kind{.runs = fast(timebase::per_billion(20)),
                              .at_1_s = 1e-10,
                              .wanders = timebase::per_billion(3)};
  clocksim::oscillator clock(kind, 1);
  clocksim::gnss_receiver gps({}, 2); // the defaults are those of a good timing receiver
  // The antenna is gone from 4 o'clock to 7.
  if (!gps.add_outage({.from = timebase::s(4 * 3600), .lasting = timebase::s(3 * 3600)}))
    return 1; // it has eight already

  // The program under test: a loop with a time constant of ten minutes.
  servo::clock_steering loop(
      {.time_constant = timebase::s(600), .at_most = timebase::per_million(1)});

  for (std::int64_t second = 0; second < 12 * 3600; ++second) {
    if (const auto pulse = gps.pps(second); pulse.valid) // what the hardware would measure
      loop.update(clock.offset() + ahead(timebase::s(pulse.error)), timebase::s(1));
    clock.step(timebase::s(1), {.steered = loop.steered()});
    draw(second, clock.phase()); // the truth, which no hardware shows
  }
  // guide: end

  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 560 350\" width=\"560\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#666666\">\n"
            "<rect width=\"560\" height=\"350\" rx=\"8\" fill=\"#ffffff\"/>\n"
            "<text x=\"14\" y=\"24\" fill=\"#191919\">The clock is off by</text>");
  std::printf("<rect x=\"%.0f\" y=\"50\" width=\"%.0f\" height=\"262\" fill=\"#f3f3f3\"/>\n",
              across(4 * 3600), across(3 * 3600) - across(0));
  for (int us = -10; us <= 10; us += 5)
    std::printf("<path stroke=\"#e7e7e7\" d=\"M60 %.0fH520\"/>"
                "<text x=\"52\" y=\"%.0f\" text-anchor=\"end\">%d us</text>\n",
                down(us * 1e-6), down(us * 1e-6) + 4, us);
  for (int hour = 0; hour <= 12; hour += 2)
    std::printf("<text x=\"%.0f\" y=\"334\" text-anchor=\"middle\">%d h</text>\n",
                across(hour * 3600), hour);
  std::printf("<polyline fill=\"none\" stroke=\"#257de0\" stroke-width=\"2.5\" points=\"%s\"/>\n"
              "<text x=\"%.0f\" y=\"68\" text-anchor=\"middle\" fill=\"#191919\">no GPS</text>\n"
              "</svg>\n",
              line.c_str(), across(5 * 3600 + 1800));
}
