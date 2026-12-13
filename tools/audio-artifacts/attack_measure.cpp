// Fixed causal-onset study; no timing/performance assertions or hidden lookahead.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_dynamics/band.hpp>
int main() {
  using namespace vtr;
  std::puts("rate,phase,punch,fast_ms,rise_ms,gain_1ms,gain_5ms,gain_10ms,gain_20ms,best_gain_50ms,"
            "output_rms_first5ms,input_rms_first5ms");
  for (double rate : {10000., 48000., 192000.})
    for (double phase : {0., 1.57079632679489661923})
      for (double punch : {0., .75, 1.})
        for (bool quicker : {false, true}) {
          audio_dynamics::config cfg;
          cfg.amount = 1;
          cfg.punch_preserve = punch;
          cfg.curve = {-30, 4, 6, 6};
          if (quicker) {
            cfg.fast_seconds = .002;
            cfg.relief_rise_seconds = .001;
          }
          const auto plan = audio_dynamics::prepare(rate, cfg);
          if (!plan)
            return 1;
          std::array<signal_filter::section_state, 1> band{};
          std::array<audio_dynamics::group_state, 1> group{};
          std::array<audio_dynamics::group_geometry, 1> links{};
          std::array<double, 1> bands{}, energy{};
          audio_dynamics::processor node;
          if (!node.bind(*plan, {1}, {band, group, links, bands, energy}))
            return 1;
          const auto onset = static_cast<std::size_t>(2 * rate),
                     tail = static_cast<std::size_t>(.05 * rate);
          std::array<double, 4> gain{};
          double best = -6, output_energy = 0, input_energy = 0;
          std::size_t energy_count = 0;
          for (std::size_t n = 0; n < onset + tail; ++n) {
            const double x =
                (n < onset ? .25 : 1) *
                std::sin(2 * 3.14159265358979323846 * 120 * static_cast<double>(n) / rate + phase);
            std::array<double, 1> frame{x};
            if (!node.process(frame))
              return 1;
            if (n >= onset) {
              const auto at = n - onset;
              for (std::size_t i = 0; i < gain.size(); ++i) {
                constexpr std::array<double, 4> seconds{.001, .005, .01, .02};
                if (at == static_cast<std::size_t>(seconds[i] * rate))
                  gain[i] = group[0].gain_db;
              }
              best = std::max(best, group[0].gain_db);
              if (at < static_cast<std::size_t>(.005 * rate)) {
                output_energy += frame[0] * frame[0];
                input_energy += x * x;
                ++energy_count;
              }
            }
          }
          const double count = static_cast<double>(energy_count);
          std::printf("%.17g,%.17g,%.17g,%.17g,%.17g,%.17g,%.17g,%.17g,%.17g,%.17g,%.17g,%.17g\n",
                      rate, phase, punch, cfg.fast_seconds * 1000, cfg.relief_rise_seconds * 1000,
                      gain[0], gain[1], gain[2], gain[3], best, std::sqrt(output_energy / count),
                      std::sqrt(input_energy / count));
        }
}
