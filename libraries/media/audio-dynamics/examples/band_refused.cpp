// Settings that make no band, and a frame that breaks one that runs.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_dynamics/band.hpp>

namespace dynamics = vtr::audio_dynamics;

// guide: why
const char* why(dynamics::error e) {
  switch (e) {
  case dynamics::error::invalid_parameter:
    return "a setting is out of its range";
  case dynamics::error::design:
    return "no such band at this sample rate";
  case dynamics::error::nonfinite_input:
    return "a sample is infinite, or not a number";
  default:
    return "the program uses the band wrongly";
  }
}
// guide: end

int main() {
  // guide: settings
  dynamics::config settings;
  settings.amount = 50; // percent? no: 0 to 1
  if (const auto plan = dynamics::prepare(48000, settings); !plan)
    std::printf("amount 50: %s\n", why(plan.error()));
  settings.amount = 0.5;
  settings.frequency_hz = 5000;
  if (const auto plan = dynamics::prepare(8000, settings); !plan)
    std::printf("5 kHz at 8000 samples a second: %s\n", why(plan.error()));
  // guide: end

  const auto plan = dynamics::prepare(48000);
  std::array<vtr::signal_filter::section_state, 2> filter;
  std::array<dynamics::group_state, 1> control;
  std::array<dynamics::group_geometry, 1> link;
  std::array<double, 2> bands;
  std::array<double, 1> energy;
  dynamics::processor band;
  if (!plan || !band.bind(*plan, {.channels = 2}, {filter, control, link, bands, energy}))
    return 1;
  // guide: frames
  for (std::array<double, 2> frame : {std::array{0.1, 0.2}, {0.1, NAN}, {0.3, 0.4}})
    if (const auto done = band.process(frame); !done) {
      std::printf("channel %zu: %s\n", done.error().channel, why(done.error().code));
      band.reset(); // else each later frame is refused too
    }
  // guide: end
}
