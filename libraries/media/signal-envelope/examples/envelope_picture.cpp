// Draws a drum loop with a fast and a slow envelope over it, as an SVG picture on a card of
// its own, so that it reads the same on a light page and on a dark one.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/signal_envelope/envelope.hpp>

using namespace vtr::signal_envelope;

constexpr int columns = 560, per_column = 72; // 0.84 seconds at 48 kHz

double drum(int i) {
  const double t = i / 48000.0, beat = std::fmod(t, 0.28);
  return 0.95 * std::exp(-12 * beat) * std::sin(600 * beat + 30 * (1 - std::exp(-30 * beat)));
}

void line(const char* color, const std::array<double, columns>& level) {
  std::printf("<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"2.5\" points=\"", color);
  for (int x = 0; x < columns; x += 2)
    std::printf("%d,%.1f ", 24 + x, 130 - 86 * level[x]);
  std::puts("\"/>");
}

int main() {
  std::puts("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 610 232\" width=\"610\" "
            "font-family=\"sans-serif\" font-size=\"14\" fill=\"#24292f\">\n"
            "<rect width=\"610\" height=\"232\" rx=\"8\" fill=\"#f3f4f6\"/>");
  const auto fast = smoothing::prepare(48000, 0.005), slow = smoothing::prepare(48000, 0.1);
  if (!fast || !slow)
    return 1;

  power_state a, b;
  std::array<double, columns> level_a, level_b;
  std::printf("<path stroke=\"#a8b1ba\" d=\"");
  for (int x = 0; x < columns; ++x) {
    double low = 0, high = 0;
    for (int i = x * per_column; i < (x + 1) * per_column; ++i) {
      const double sample = drum(i);
      low = std::min(low, sample);
      high = std::max(high, sample);
      a = evaluate(*fast, a, 2 * sample * sample).value_or(a);
      b = evaluate(*slow, b, 2 * sample * sample).value_or(b);
    }
    level_a[x] = std::sqrt(a.value);
    level_b[x] = std::sqrt(b.value);
    std::printf("M%d.5 %.1fV%.1f", 24 + x, 130 - 86 * high, 130 - 86 * low + 0.5);
  }
  std::puts("\"/>");
  line("#f47230", level_a);
  line("#257de0", level_b);
  std::puts("<path d=\"M260 26h22\" stroke=\"#f47230\" stroke-width=\"3\"/>\n"
            "<text x=\"290\" y=\"31\">5 ms: each hit</text>\n"
            "<path d=\"M416 26h22\" stroke=\"#257de0\" stroke-width=\"3\"/>\n"
            "<text x=\"446\" y=\"31\">100 ms: the loop</text>\n"
            "</svg>");
}
