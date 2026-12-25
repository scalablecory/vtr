// Settings that make no band, and a frame that breaks one that runs.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_dynamics/band.hpp>

namespace dynamics = vtr::audio_dynamics;

int main() {
  // guide: settings
  dynamics::config settings;
  settings.amount = 50; // percent? no: 0 to 1
  if (const auto plan = dynamics::prepare(48000, settings); !plan)
    std::printf("amount 50: %s\n", describe(plan.error()));
  settings.amount = 0.5;
  settings.frequency_hz = 5000;
  if (const auto plan = dynamics::prepare(8000, settings); !plan)
    std::printf("5 kHz at 8000 samples a second: %s\n", describe(plan.error()));
  // guide: end

  const auto plan = dynamics::prepare(48000);
  dynamics::workspace<2> memory; // stereo
  dynamics::processor band;
  if (!plan || !band.bind(*plan, {.channels = 2}, memory))
    return 1;
  // guide: frames
  for (std::array<double, 2> frame : {std::array{0.1, 0.2}, {0.1, NAN}, {0.3, 0.4}})
    if (const auto done = band.process(frame); !done) {
      std::printf("channel %zu: %s\n", done.error().channel, describe(done.error().code));
      band.reset(); // else each later frame is refused too
    }
  // guide: end
}
