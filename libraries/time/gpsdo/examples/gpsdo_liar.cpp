// Asks four receivers for the time while one of them starts to lie, slowly, and draws the lie, the
// average of the four and the library's answer, an SVG picture.
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vtr/clocksim/clocksim.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;

namespace {
double across(std::int64_t second) { return 60 + double(second) / 60 * 3.2; }
double down(double seconds) { return 300 - seconds * 1e9 * 0.42; }

class line {
public:
  void add(std::int64_t second, double seconds) {
    char text[40];
    std::snprintf(text, sizeof text, "%.1f,%.1f ", across(second), down(seconds));
    points_ += second % 60 == 0 ? text : "";
  }
  void print(const char* color, const char* name, double y) const {
    std::printf("<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"2.5\" points=\"%s\"/>\n"
                "<text x=\"450\" y=\"%.0f\" fill=\"#191919\">%s</text>\n",
                color, points_.c_str(), y, name);
  }

private:
  std::string points_;
};
} // namespace

int main() {
  line liar, average, answer;

  // guide: four
  gpsdo::clock_ensemble_config<4> about;
  about.local = {.q1 = 1e-24, .q2 = 1e-29, .q3 = 1e-38}; // the quartz that all are read against
  for (auto& receiver : about.members)
    receiver = {.role = gpsdo::member_role::reference, .variance = 2.1e-9 * 2.1e-9};
  gpsdo::clock_ensemble<4> all(about);

  clocksim::oscillator quartz({.y0 = 2e-8, .noise = {.q1 = 1e-24, .q2 = 1e-29}}, 1);
  std::array<clocksim::gnss_receiver, 4> receivers{{{{}, 10}, {{}, 11}, {{}, 12}, {{}, 13}}};

  for (std::int64_t second = 0; second < 7200; ++second) {
    std::array<gpsdo::phase_sample, 4> seen;
    for (std::size_t i = 0; i < 4; ++i) {
      const auto pulse = receivers[i].pps(second);
      seen[i] = {pulse.valid, second, quartz.phase() + pulse.error + pulse.qerr};
    }
    if (second >= 1800)
      seen[2].phase += 1e-10 * double(second - 1800); // number 2 lies, 0.1 ns more each second

    all.update(seen);

    // The picture: each less the truth.
    const double sum = seen[0].phase + seen[1].phase + seen[2].phase + seen[3].phase;
    liar.add(second, seen[2].phase - quartz.phase());
    average.add(second, sum / 4 - quartz.phase());
    answer.add(second, all.time().phase - quartz.phase());
    quartz.step(1);
  }
  // guide: end

  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 560 350\" width=\"560\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#666666\">\n"
            "<rect width=\"560\" height=\"350\" rx=\"8\" fill=\"#ffffff\"/>\n"
            "<text x=\"14\" y=\"24\" fill=\"#191919\">Off by</text>");
  for (int ns = 0; ns <= 600; ns += 200)
    std::printf("<path stroke=\"#e7e7e7\" d=\"M60 %.0fH444\"/>"
                "<text x=\"52\" y=\"%.0f\" text-anchor=\"end\">%d ns</text>\n",
                down(ns * 1e-9), down(ns * 1e-9) + 4, ns);
  for (int minute = 0; minute <= 120; minute += 30)
    std::printf("<text x=\"%.0f\" y=\"334\" text-anchor=\"middle\">%d min</text>\n",
                across(minute * 60), minute);
  liar.print("#f47230", "the liar", down(540e-9) + 4);
  average.print("#00b894", "average of four", down(135e-9) + 4);
  answer.print("#257de0", "the answer", down(0) + 4);
  std::puts("</svg>");
}
