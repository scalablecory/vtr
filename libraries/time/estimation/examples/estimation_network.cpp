// Finds out how far a computer's clock is off from readings over a network, each wrong by some
// milliseconds, and says how well it knows, also while the network is down. Draws it, an SVG
// picture.
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vtr/estimation/clock_model.hpp>
#include <vtr/estimation/kalman.hpp>

namespace estimation = vtr::estimation;

namespace {
const estimation::clock_noise wander{.q1 = 1e-10, .q2 = 1e-15}; // of a computer's crystal

// The computer's clock and the network, made up.
class simulation {
public:
  double off = 0.005; // what is to be found out, in seconds
  double reading() { return off + 0.005 * noise(); }
  void minute_passes() {
    rate_ += std::sqrt(wander.q2 * 60) * noise();
    off += rate_ * 60 + std::sqrt(wander.q1 * 60) * noise();
  }

private:
  double noise() { // about 1 in size
    double sum = 0;
    for (int i = 0; i < 12; ++i)
      sum += double(random_()) / 4294967296.0 - 0.5;
    return sum;
  }
  std::mt19937 random_{6};
  double rate_ = 3e-6;
};

class chart {
public:
  void reading(int minute, double seconds) {
    dots_ += "<circle r=\"2\" transform=\"translate(" + point(minute, seconds) + ")\"/>";
  }
  void known(int minute, double best, double give_or_take) {
    if (minute < 5)
      return; // off the paper
    known_ += point(minute, best) + " ";
    band_ =
        point(minute, best - give_or_take) + " " + band_ + " " + point(minute, best + give_or_take);
  }
  void truth(int minute, double seconds) { truth_ += point(minute, seconds) + " "; }
  void print() const;

private:
  static double across(int minute) { return 60 + minute * 2.6; }
  static double down(double seconds) { return 280 - seconds * 1e3 * 5; }
  static std::string point(int minute, double seconds) {
    char text[40];
    std::snprintf(text, sizeof text, "%.1f,%.1f", across(minute), down(seconds));
    return text;
  }
  std::string dots_, known_, band_, truth_;
};

void chart::print() const {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 560 350\" width=\"560\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#666666\">\n"
            "<rect width=\"560\" height=\"350\" rx=\"8\" fill=\"#ffffff\"/>\n"
            "<text x=\"14\" y=\"24\" fill=\"#191919\">The clock is off by</text>");
  for (int ms = 0; ms <= 40; ms += 10)
    std::printf("<path stroke=\"#e7e7e7\" d=\"M60 %.0fH528\"/>"
                "<text x=\"52\" y=\"%.0f\" text-anchor=\"end\">%d ms</text>\n",
                down(ms * 1e-3), down(ms * 1e-3) + 4, ms);
  for (int minute = 0; minute <= 180; minute += 60)
    std::printf("<text x=\"%.0f\" y=\"334\" text-anchor=\"middle\">%d min</text>\n", across(minute),
                minute);
  std::printf("<polygon fill=\"#f47230\" fill-opacity=\"0.2\" points=\"%s\"/>\n", band_.c_str());
  std::printf("<g fill=\"#257de0\">%s</g>\n", dots_.c_str());
  std::printf("<polyline fill=\"none\" stroke=\"#f47230\" stroke-width=\"2.5\" points=\"%s\"/>\n",
              known_.c_str());
  std::printf("<polyline fill=\"none\" stroke=\"#191919\" stroke-dasharray=\"4 4\" "
              "points=\"%s\"/>\n",
              truth_.c_str());
  std::puts("<g fill=\"#191919\"><text x=\"76\" y=\"122\">readings</text>"
            "<text x=\"300\" y=\"104\">the network is down</text>"
            "<text x=\"330\" y=\"300\">dashed: the truth</text></g>\n</svg>");
}
} // namespace

int main() {
  simulation computer;
  chart picture;

  // guide: filter
  estimation::ud_kalman<2> clock; // how far it is off (s), and by how much more each second
  clock.init({}, vtr::linalg::matrix<2, 2>::diagonal({1, 1e-8})); // it could be 1 s, and 100 ppm

  for (int minute = 0; minute <= 180; ++minute) {
    clock.predict(estimation::clock_transition2(60), estimation::clock_process_noise2(wander, 60));
    if (minute < 80 || minute >= 140) { // in between the network is down
      const double reading = computer.reading();
      clock.update({{1, 0}}, reading, 0.005 * 0.005); // off by about 5 ms; it shows no rate
      picture.reading(minute, reading);
    }
    picture.known(minute, clock.state()[0], 2 * std::sqrt(clock.variance(0)));
    picture.truth(minute, computer.off);
    computer.minute_passes();
  }
  // guide: end
  picture.print();
}
