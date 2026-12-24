// Three filters from the formulas in a textbook: keep the lows, keep the highs, take one
// whistle out.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <expected>
#include <numbers>
#include <vtr/filter_design/bands.hpp>
#include <vtr/filter_design/design.hpp>

namespace design = vtr::filter_design;

// guide: shapes
using result = std::expected<design::section, design::error>;

// `hz` as the textbook's w, bent so that it comes out of `bilinear` in the right place.
double corner(double rate, double hz) {
  return 2 * rate * std::tan(std::numbers::pi * hz / rate);
}

// Butterworth, 12 dB an octave: 1 / (1 + 1.41 s/w + (s/w)^2), and (s/w)^2 over the same.
result low_pass(double rate, double hz) {
  const double w = corner(rate, hz);
  return design::bilinear({1, 0, 0}, {1, std::numbers::sqrt2 / w, 1 / (w * w)}, rate);
}
result high_pass(double rate, double hz) {
  const double w = corner(rate, hz);
  return design::bilinear({0, 0, 1 / (w * w)}, {1, std::numbers::sqrt2 / w, 1 / (w * w)}, rate);
}
// Takes out `hz` and little else; the larger `q`, the less.
result notch(double rate, double hz, double q) {
  const double w = corner(rate, hz);
  return design::bilinear({1, 0, 1 / (w * w)}, {1, 1 / (q * w), 1 / (w * w)}, rate);
}
// guide: end

// In dB, rounded to a whole one; -100 dB is as good as nothing.
int response(const design::section& s, double rate, double hz) {
  const auto z = std::polar(1.0, -2 * std::numbers::pi * hz / rate);
  const auto h = (s.b0 + z * (s.b1 + z * s.b2)) / (1.0 + z * (s.a1 + z * s.a2));
  return int(std::lround(20 * std::log10(std::max(std::abs(h), 1e-5))));
}

int main() {
  const auto low = low_pass(48000, 1000), high = high_pass(48000, 1000),
             whistle = notch(48000, 1000, 10), band = design::normalized_bandpass(48000, 1000, 2);
  if (!low || !high || !whistle || !band)
    return 1;
  std::puts("            low    high   notch    band");
  for (const double hz : {125, 250, 500, 900, 1000, 1100, 2000, 4000, 8000})
    std::printf("%5.0f Hz %6d  %6d  %6d  %6d\n", hz, response(*low, 48000, hz),
                response(*high, 48000, hz), response(*whistle, 48000, hz),
                response(*band, 48000, hz));
}
