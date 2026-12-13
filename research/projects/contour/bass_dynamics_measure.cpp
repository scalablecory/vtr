// Real-processor artifact probe, not a listening or universal quality verdict.
// tools/probe.py research/projects/contour/bass_dynamics_measure.cpp
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <vtr/audio_dynamics/band.hpp>

int two_tone(unsigned rate) {
  vtr::audio_dynamics::config cfg;
  cfg.amount = 1;
  auto plan = vtr::audio_dynamics::prepare(rate, cfg);
  if (!plan)
    return 1;
  std::array<vtr::signal_filter::section_state, 1> state{};
  std::array<vtr::audio_dynamics::group_state, 1> groups{};
  std::array<vtr::audio_dynamics::group_geometry, 1> links{};
  std::array<double, 1> band{}, energy{};
  vtr::audio_dynamics::processor node;
  if (!node.bind(*plan, {1}, {state, groups, links, band, energy}))
    return 2;
  constexpr std::array<double, 6> frequencies{40, 70, 10, 100, 150, 180};
  std::array<std::complex<long double>, 6> sums{};
  long double dc = 0;
  for (unsigned n = 0; n < rate * 3; ++n) {
    const auto angle = 2 * std::acos(-1.) * n / rate;
    std::array<double, 1> frame{
        static_cast<float>(.2 * std::sin(40 * angle) + .2 * std::sin(70 * angle))};
    if (!node.process(frame))
      return 3;
    if (n >= rate * 5 / 2) {
      dc += frame[0];
      for (std::size_t k = 0; k < frequencies.size(); ++k)
        sums[k] += static_cast<long double>(frame[0]) *
                   std::polar(1.L, -2 * std::acos(-1.L) * frequencies[k] * n / rate);
    }
  }
  const auto fundamentals = std::norm(sums[0]) + std::norm(sums[1]);
  long double products = 0;
  for (std::size_t k = 2; k < sums.size(); ++k)
    products += std::norm(sums[k]);
  std::printf("rate=%u two_tone=40+70 amplitude_each=.2 selected_imd=%.9Lg dc_relative_rms=%.9Lg\n",
              rate, std::sqrt(products / fundamentals), std::abs(dc) / std::sqrt(2 * fundamentals));
  return 0;
}
int main() {
  constexpr double pi = 3.14159265358979323846;
  for (unsigned rate : {10000u, 48000u, 192000u})
    for (double frequency : {40., 120.})
      for (double amplitude : {.2, .5}) {
        vtr::audio_dynamics::config cfg;
        cfg.amount = 1;
        auto plan = vtr::audio_dynamics::prepare(rate, cfg);
        if (!plan)
          return 1;
        std::array<vtr::signal_filter::section_state, 1> states{};
        std::array<vtr::audio_dynamics::group_state, 1> groups{};
        std::array<vtr::audio_dynamics::group_geometry, 1> links{};
        std::array<double, 1> b{}, e{};
        vtr::audio_dynamics::processor processor;
        if (!processor.bind(*plan, {1}, {states, groups, links, b, e}))
          return 2;
        std::array<std::complex<long double>, 5> sums{};
        double low_gain = 0, high_gain = -120, peak = 0;
        for (unsigned n = 0; n < rate * 3; ++n) {
          const double x = static_cast<float>(amplitude * std::sin(2 * pi * frequency * n / rate));
          std::array<double, 1> frame{x};
          if (!processor.process(frame))
            return 3;
          if (n >= rate * 5 / 2) {
            low_gain = std::min(low_gain, groups[0].gain_db);
            high_gain = std::max(high_gain, groups[0].gain_db);
            peak = std::max(peak, std::abs(frame[0]));
            for (unsigned h = 1; h <= 5; ++h)
              sums[h - 1] += static_cast<long double>(frame[0]) *
                             std::polar(1.L, -2 * std::acos(-1.L) * frequency * h * n / rate);
          }
        }
        long double harmonics = 0;
        for (unsigned h = 1; h < 5; ++h)
          harmonics += std::norm(sums[h]);
        const auto thd = std::sqrt(harmonics / std::norm(sums[0]));
        std::printf("rate=%u tone=%.0f amplitude=%.1f gain=[%.6f,%.6f]dB ripple=%.6fdB "
                    "harmonics2to5=%.9Lg peak=%.9g\n",
                    rate, frequency, amplitude, low_gain, high_gain, high_gain - low_gain, thd,
                    peak);
      }
  for (unsigned rate : {10000u, 48000u, 192000u})
    if (two_tone(rate))
      return 4;
}
