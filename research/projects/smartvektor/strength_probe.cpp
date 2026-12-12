// Hosted research probe, not a runtime primitive or an audible-quality test.
// tools/probe.py research/projects/smartvektor/strength_probe.cpp
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <vtr/smartvektor/model.hpp>

int main() {
  constexpr std::array rates{10000., 11111.25, 44100., 48000., 96000., 192000.};
  constexpr std::array knobs{0., 9900. / 99900., 1.};
  double worst = 0, at_rate = 0, at_frequency = 0, at_bass = 0, at_treble = 0;
  double at_strength = 0, at_wet = 0, at_mixed = 0;
  std::size_t cases = 0;
  for (double rate : rates)
    for (double bass : knobs)
      for (double treble : knobs) {
        auto sections = vtr::smartvektor::prepare(rate, {bass, treble});
        if (!sections)
          return 1;
        for (unsigned i = 0; i <= 1000; ++i) {
          const double frequency = 20 * std::pow(std::min(20000., .45 * rate) / 20, i / 1000.);
          const auto z = std::polar(1., -2 * vtr::fmath::pi * frequency / rate);
          std::complex<double> h = 1.;
          for (const auto& c : *sections)
            h *= (c.b0 + c.b1 * z + c.b2 * z * z) / (1. + c.a1 * z + c.a2 * z * z);
          // Analytic minimum of |1+s*(H-1)|^2 over continuous strength [0,1].
          const auto delta = h - 1.;
          const double squared = std::norm(delta);
          if (!std::isfinite(squared) || !std::isfinite(std::abs(h)))
            return 2;
          if (!squared)
            continue;
          const double strength = std::clamp((1 - h.real()) / squared, 0., 1.);
          const double wet = std::abs(h), mixed = std::abs(1. + strength * delta);
          const double dip = 20 * std::log10(std::min(1., wet) / std::max(mixed, 1e-300));
          ++cases;
          if (dip > worst) {
            worst = dip;
            at_rate = rate;
            at_frequency = frequency;
            at_bass = bass;
            at_treble = treble;
            at_strength = strength;
            at_wet = 20 * std::log10(wet);
            at_mixed = 20 * std::log10(std::max(mixed, 1e-300));
          }
        }
      }
  std::printf("sampled cases %zu; largest dip below both endpoints %.9g dB\n", cases, worst);
  std::printf("rate %.9g Hz; tone %.9g Hz; bass %.9g; treble %.9g; strength %.9g\n", at_rate,
              at_frequency, at_bass, at_treble, at_strength);
  std::printf("dry 0 dB; wet %.9g dB; mixed %.9g dB\n", at_wet, at_mixed);
}
