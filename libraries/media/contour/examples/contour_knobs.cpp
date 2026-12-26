// What the bass knob does at each pitch, for a program that draws it, and how much room each
// place of it needs.
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/contour/enhancer.hpp>
#include <vtr/filter_design/response.hpp>

namespace contour = vtr::contour;

int main() {
  std::puts("bass    20 Hz  30 Hz  60 Hz 120 Hz 200 Hz 400 Hz  1 kHz 10 kHz   room");
  for (const double bass : {0.0, 0.1, 0.2, 0.4, 0.6, 0.8, 1.0}) {
    // guide: curve
    const auto filters = contour::prepare(48000, {.bass = bass}); // for 48000 samples a second
    if (!filters)
      return 1;
    const auto louder_by = [&](double hz) {
      return vtr::filter_design::response_db(std::span(*filters), 48000, hz);
    };
    // guide: end
    std::printf("%4.1f  ", bass);
    for (const double hz : {20, 30, 60, 120, 200, 400, 1000, 10000})
      std::printf(" %+6.1f", std::round(10 * louder_by(hz)) / 10 + 0.0);
    std::printf(" %6.1f\n", contour::room({.bass = bass}).value);
  }
}
