// Tells three clocks apart when none is known to be good: reads the time that one counter saw
// on each, in nanoseconds, a line of three each second, and draws how steady each is, an SVG
// picture.
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vtr/stability/confidence.hpp>
#include <vtr/stability/streaming.hpp>

namespace stability = vtr::stability;

namespace {
// guide: pair
constexpr std::array<std::uint64_t, 7> spans{1, 3, 10, 30, 100, 300, 1000};

// Two clocks against each other: the counter's own error is in both, and cancels.
struct pair {
  std::array<stability::history<>::entry, 2048> storage;
  stability::history<> history{storage};
  stability::adev<spans.size()> changes{spans, 1'000'000'000};

  void add(long long a, long long b) {
    history.push(a - b);
    changes.update(history);
  }
  double variance(std::size_t i) const {
    const auto v = changes.variance(i);
    return v ? v->to_double() : 0;
  }
};
// guide: end

// Where a span and a deviation are in the picture: ten times more is as far everywhere.
double across(double seconds) { return 70 + std::log10(seconds) * 146; }
double down(double deviation) { return 40 + (std::log10(1e-7) - std::log10(deviation)) * 80; }

struct curve {
  const char* name;
  const char* color;
  std::string points;
  double end = 0;
  void add(double seconds, double variance) {
    if (variance <= 0)
      return; // too close to zero for this record: no point rather than a wrong one
    char text[40];
    end = down(std::sqrt(variance));
    std::snprintf(text, sizeof text, "%.1f,%.1f ", across(seconds), end);
    points += text;
  }
};
} // namespace

int main() {
  // guide: hat
  static pair ab, ac, bc;
  for (long long a, b, c; std::scanf("%lld %lld %lld", &a, &b, &c) == 3;) {
    ab.add(a, b);
    ac.add(a, c);
    bc.add(b, c);
  }

  curve curves[]{{"GPS receiver", "#257de0", "", 0},
                 {"crystal 1", "#f47230", "", 0},
                 {"crystal 2", "#00b894", "", 0}};
  for (std::size_t i = 0; i < spans.size(); ++i) {
    const double seconds = double(spans[i]);
    const stability::hat each =
        stability::three_cornered_hat(ab.variance(i), ac.variance(i), bc.variance(i));
    curves[0].add(seconds, each.a);
    curves[1].add(seconds, each.b);
    curves[2].add(seconds, each.c);
  }
  // guide: end
  if (!std::feof(stdin)) // the picture would show the seconds before that line alone
    return std::fputs("a line does not have three whole numbers\n", stderr), 1;

  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 620 420\" width=\"620\" "
            "font-family=\"sans-serif\" font-size=\"13\" fill=\"#666666\">\n"
            "<rect width=\"620\" height=\"420\" rx=\"8\" fill=\"#ffffff\"/>\n"
            "<g stroke=\"#e7e7e7\">");
  for (int e = 0; e <= 3; ++e)
    std::printf("<path d=\"M%.0f 40V360\"/>\n", across(std::pow(10, e)));
  for (int e = 7; e <= 11; ++e)
    std::printf("<path d=\"M70 %.0fH508\"/>\n", down(std::pow(10, -e)));
  std::puts("</g>\n<g text-anchor=\"middle\">");
  int e = 0;
  for (const char* name : {"1 s", "10 s", "2 minutes", "17 minutes"})
    std::printf("<text x=\"%.0f\" y=\"380\">%s</text>\n", across(std::pow(10, e++)), name);
  std::puts("<text x=\"290\" y=\"404\">watched over</text>\n</g>\n<g text-anchor=\"end\">");
  for (e = 7; e <= 11; ++e)
    std::printf("<text x=\"62\" y=\"%.0f\">1e-%d</text>\n", down(std::pow(10, -e)) + 4, e);
  std::puts("</g>\n<text x=\"14\" y=\"24\" fill=\"#191919\">The rate changes by</text>");
  for (const curve& c : curves)
    std::printf("<polyline points=\"%s\" fill=\"none\" stroke=\"%s\" stroke-width=\"2.5\"/>\n"
                "<text x=\"518\" y=\"%.0f\" fill=\"#191919\">%s</text>\n",
                c.points.c_str(), c.color, c.end + 4, c.name);
  std::puts("</svg>");
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the picture"), 1;
}
