// Draws the satellites that a receiver reports, as they stand in the sky: an SVG picture on
// standard output, from what the receiver sends to standard input.
#include <cmath>
#include <cstdio>
#include <format>
#include <map>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <vtr/nmea/nmea.hpp>

namespace nmea = vtr::nmea;

struct system_style {
  char letter;
  const char* color;
};
system_style style_of(std::string_view talker) {
  return talker == "GP"                     ? system_style{'G', "#257de0"} // GPS
         : talker == "GL"                   ? system_style{'R', "#f47230"} // GLONASS
         : talker == "GA"                   ? system_style{'E', "#00b894"} // Galileo
         : talker == "GB" || talker == "BD" ? system_style{'C', "#666666"} // BeiDou
         : talker == "GQ"                   ? system_style{'J', "#666666"} // QZSS
                                            : system_style{'?', "#666666"};                  // another
}

// guide: draw
using sky_map = std::map<std::string, std::string>; // each satellite as it was reported last

void draw_satellites(const nmea::sentence& s, sky_map& sky) {
  const auto view = nmea::decode<nmea::gsv>(s);
  if (!view)
    return;
  const auto [letter, color] = style_of(view->talker); // "GP" is GPS, "GL" GLONASS, "GA" Galileo
  for (const nmea::gsv_satellite& sat : std::span(view->satellites).first(view->count)) {
    if (!sat.elevation_deg || !sat.azimuth_deg)
      continue; // it is somewhere, the receiver does not know where
    // Straight up is the middle of the picture, the horizon its edge.
    const double from_middle = (90 - *sat.elevation_deg) / 90.0 * 160;
    const double angle = *sat.azimuth_deg * std::numbers::pi / 180;
    const double x = 200 + from_middle * std::sin(angle);
    const double y = 200 - from_middle * std::cos(angle);
    std::string& drawn = sky[std::format("{} {}", view->talker, unsigned{sat.id})];
    if (sat.snr_dbhz) // heard: the larger the disc, the stronger
      drawn = std::format("<circle cx=\"{:.1f}\" cy=\"{:.1f}\" r=\"{:.1f}\" fill=\"{}\"/>\n", x, y,
                          *sat.snr_dbhz / 4.0, color);
    else
      drawn = std::format("<circle cx=\"{:.1f}\" cy=\"{:.1f}\" r=\"5\" fill=\"none\" "
                          "stroke=\"{}\"/>\n",
                          x, y, color);
    drawn += std::format("<text x=\"{:.1f}\" y=\"{:.1f}\">{}{}</text>\n", x, y + 24, letter,
                         unsigned{sat.id});
  }
}
// guide: end

int main() {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 400 440\" width=\"400\" "
            "font-family=\"sans-serif\" font-size=\"12\" fill=\"#444444\" "
            "text-anchor=\"middle\" stroke-width=\"2\">\n"
            "<rect width=\"400\" height=\"440\" rx=\"8\" fill=\"#ffffff\"/>\n"
            "<g fill=\"none\" stroke=\"#d5d5d5\" stroke-width=\"1\">\n"
            "<circle cx=\"200\" cy=\"200\" r=\"160\"/>\n"
            "<circle cx=\"200\" cy=\"200\" r=\"106.7\"/>\n"
            "<circle cx=\"200\" cy=\"200\" r=\"53.3\"/>\n"
            "<path d=\"M40 200H360M200 40V360\"/>\n"
            "</g>\n"
            "<g font-weight=\"bold\"><text x=\"200\" y=\"30\">N</text><text x=\"374\" "
            "y=\"204\">E</text><text x=\"200\" y=\"380\">S</text><text x=\"26\" "
            "y=\"204\">W</text></g>");
  nmea::framer framer;
  sky_map sky;
  char line[128];
  while (std::fgets(line, sizeof line, stdin))
    framer.feed_all(line, [&sky](const nmea::sentence& s) { draw_satellites(s, sky); });
  for (const auto& [satellite, drawn] : sky)
    std::fputs(drawn.c_str(), stdout);
  std::puts("<g text-anchor=\"start\"><circle cx=\"90\" cy=\"416\" r=\"6\" fill=\"#257de0\"/>"
            "<text x=\"101\" y=\"420\">GPS</text>\n"
            "<circle cx=\"160\" cy=\"416\" r=\"6\" fill=\"#f47230\"/>"
            "<text x=\"171\" y=\"420\">GLONASS</text>\n"
            "<circle cx=\"260\" cy=\"416\" r=\"6\" fill=\"#00b894\"/>"
            "<text x=\"271\" y=\"420\">Galileo</text></g>\n"
            "</svg>");
  if (sky.empty()) // the picture goes to standard output, so this does not
    return std::fputs("no satellite was reported\n", stderr), 1;
  if (std::fflush(stdout) != 0)
    return std::perror("the picture"), 1;
}
