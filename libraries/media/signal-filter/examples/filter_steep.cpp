// A steeper filter, of two sections in a row, and how much of each tone it lets through.
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/signal_filter/section.hpp>

namespace filter = vtr::signal_filter;

// guide: low_pass
// Keeps what is below 1 kHz, at 8000 samples a second.
class low_pass {
  // The rows of SciPy's butter(4, 1000, fs=8000, output='sos') without their fourth number,
  // which is 1.
  static constexpr std::array<filter::section_coefficients, 2> sections{{
      {0.0102095, 0.0204190, 0.0102095, -0.855398, 0.209715},
      {1, 2, 1, -1.113030, 0.574062},
  }};
  static_assert(filter::validate(sections[0]) && filter::validate(sections[1]));
  std::array<filter::section_state, 2> states{};

public:
  double operator()(double sample) {
    for (int s = 0; s < 2; ++s) {
      const auto result = evaluate(sections[s], states[s], sample);
      states[s] = result.next;
      sample = result.output;
    }
    return sample;
  }
};
// guide: end

int main() {
  for (const int hz : {125, 250, 500, 1000, 2000, 3000}) {
    low_pass one_channel;
    double power = 0;
    for (int i = 0; i < 8000; ++i) {
      const double heard = one_channel(std::sin(2 * std::numbers::pi * hz * i / 8000));
      if (i >= 4000) // the filter has settled
        power += heard * heard / 4000;
    }
    const double height = std::sqrt(2 * power); // of the tone that comes out; 1 went in
    const int bar = int(30 * height + 0.5);
    std::printf("%4d Hz %4.0f %%%s%.*s\n", hz, 100 * height, bar ? " " : "", bar,
                "##############################");
  }
}
