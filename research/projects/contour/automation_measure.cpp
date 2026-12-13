// Actual-node live amount fade: isolate the discrete gain-modulation increment.
// This is not a spectral, audibility, true-peak or re-enable-transient bound.
// tools/probe.py research/projects/contour/automation_measure.cpp
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_dynamics/band.hpp>
int main() {
  using namespace vtr;
  for (unsigned rate : {10000u, 48000u, 192000u})
    for (double amplitude : {.2, .5}) {
      audio_dynamics::config c;
      c.amount = .8;
      auto p = audio_dynamics::prepare(rate, c);
      if (!p)
        return 1;
      std::array<signal_filter::section_state, 1> state{};
      std::array<audio_dynamics::group_state, 1> group{};
      std::array<audio_dynamics::group_geometry, 1> links{};
      std::array<double, 1> band{}, energy{};
      audio_dynamics::processor node;
      if (!node.bind(*p, {1}, {state, group, links, band, energy}))
        return 2;
      signal_filter::section_state reference{};
      double previous_x = 0, previous_y = 0, previous_band = 0, previous_gain = 1;
      double instant = 0, maximum_gain_step = 0, maximum_modulation_step = 0;
      const auto frames = p->control().ramp_frames();
      for (unsigned n = 0; n < 2 * rate + frames; ++n) {
        const double x =
            static_cast<float>(amplitude * std::cos(2 * std::acos(-1.) * 120 * n / rate));
        if (n == 2 * rate) {
          instant = std::abs((1 - previous_gain) * previous_band);
          if (!node.set_controls({0, c.punch_preserve}))
            return 3;
        }
        std::array<double, 1> frame{x};
        if (!node.process(frame))
          return 4;
        double b = previous_band;
        if (node.current_controls().amount != 0) {
          const auto next = signal_filter::evaluate(p->coefficients(), reference, x);
          reference = next.next;
          b = next.output;
        }
        const double gain = std::pow(10., group[0].gain_db / 20);
        if (n >= 2 * rate) {
          const double increment = (gain - previous_gain) * previous_band;
          const double residual =
              (frame[0] - previous_y) - ((x - previous_x) + (gain - 1) * (b - previous_band));
          if (std::abs(residual - increment) > 1e-12)
            return 5;
          maximum_gain_step = std::max(maximum_gain_step, std::abs(gain - previous_gain));
          maximum_modulation_step = std::max(maximum_modulation_step, std::abs(increment));
        }
        previous_x = x;
        previous_y = frame[0];
        previous_band = b;
        previous_gain = gain;
      }
      if (node.current_controls().amount != 0 || node.ramp_remaining() != 0)
        return 6;
      std::printf("rate=%u amplitude=%.1f frames=%u abrupt_jump_fs=%.9g max_gain_step=%.9g "
                  "max_modulation_increment_fs=%.9g\n",
                  rate, amplitude, frames, instant, maximum_gain_step, maximum_modulation_step);
    }
}
