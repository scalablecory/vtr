// A loudspeaker's crossover, from its parts list: what the tweeter gets to hear.
#include <cmath>
#include <complex>
#include <cstdio>
#include <expected>
#include <numbers>
#include <vtr/filter_design/design.hpp>

namespace design = vtr::filter_design;

struct crossover {
  design::section first, second;
};

// guide: circuit
// A capacitor in series, a coil across, another capacitor in series, then the tweeter:
//   H(s) = w s^3 / (1 + u s + v s^2 + w s^3)
std::expected<crossover, design::error> tweeter(double rate, double c1, double coil, double c2,
                                                double ohms) {
  const double u = c2 * ohms, v = coil * (c1 + c2), w = coil * c1 * c2 * ohms;
  const auto parts = design::factor_cubic(u, v, w); // (1 + first s)(1 + linear s + quadratic s^2)
  if (!parts)
    return std::unexpected(parts.error());
  const auto first = design::bilinear({0, parts->first, 0}, {1, parts->first, 0}, rate, true);
  const auto second = design::bilinear({0, 0, parts->quadratic},
                                       {1, parts->linear, parts->quadratic}, rate);
  if (!first || !second)
    return std::unexpected(design::error::unrepresentable);
  return crossover{*first, *second};
}
// guide: end

double response(const design::section& s, double rate, double hz) {
  const auto z = std::polar(1.0, -2 * std::numbers::pi * hz / rate);
  return 20 * std::log10(std::abs((s.b0 + z * (s.b1 + z * s.b2)) / (1.0 + z * (s.a1 + z * s.a2))));
}

int main() {
  const double rate = 96000, c1 = 4.4e-6, coil = 0.32e-3, c2 = 13.3e-6, ohms = 8; // F, H, F
  const auto parts = tweeter(rate, c1, coil, c2, ohms);
  if (!parts) {
    std::puts("these parts make no filter");
    return 1;
  }
  std::puts("         circuit   copy");
  for (const double hz : {375, 750, 1500, 3000, 6000, 12000}) {
    // The circuit itself, from the impedances of its parts.
    const std::complex<double> s(0, 2 * std::numbers::pi * hz);
    const auto behind = 1.0 / (1.0 / (s * coil) + 1.0 / (1.0 / (s * c2) + ohms));
    const auto circuit = behind / (1.0 / (s * c1) + behind) * ohms / (1.0 / (s * c2) + ohms);
    std::printf("%5.0f Hz  %6.1f %6.1f dB\n", hz, 20 * std::log10(std::abs(circuit)),
                response(parts->first, rate, hz) + response(parts->second, rate, hz) + 0.0);
  }
}
