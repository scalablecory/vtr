// Two knobs for a person, from 0 to 10, and how much louder each pitch comes out than 1 kHz.
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <numbers>
#include <vtr/contour/model.hpp>

// guide: knobs
// From 0 to 10: up is more.
vtr::contour::controls from_screen(double bass, double treble) {
  return {.bass = std::pow(bass / 10, 4), .treble = std::pow(1 - treble / 10, 3)};
}
// guide: end

using filters = std::array<vtr::signal_filter::section_coefficients, 4>;

// In dB, at 48000 samples a second.
double response(const filters& all, double hz) {
  const auto z = std::polar(1.0, -2 * std::numbers::pi * hz / 48000);
  std::complex<double> h = 1;
  for (const auto& s : all)
    h *= (s.b0 + z * (s.b1 + z * s.b2)) / (1.0 + z * (s.a1 + z * s.a2));
  return 20 * std::log10(std::abs(h));
}

int main() {
  std::puts("bass treble   30 Hz  60 Hz 120 Hz 400 Hz  1 kHz  3 kHz  8 kHz 16 kHz");
  for (const auto [bass, treble] : {std::array{0, 0}, {2, 0}, {4, 0}, {6, 0}, {10, 0},
                                    {10, 2}, {10, 4}, {10, 6}, {10, 10}}) {
    const auto all = vtr::contour::prepare(48000, from_screen(bass, treble));
    if (!all)
      return 1;
    std::printf("%4d %6d ", bass, treble);
    for (const double hz : {30, 60, 120, 400, 1000, 3000, 8000, 16000})
      std::printf(" %+6.1f", response(*all, hz) - response(*all, 1000) + 0.0);
    std::puts("");
  }
}
