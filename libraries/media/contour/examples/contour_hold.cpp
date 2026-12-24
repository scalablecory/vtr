// More bass while the music is soft, and no boom when it gets loud: Contour with a band that
// is held back.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/contour/dynamics.hpp>

namespace audio = vtr::audio_process;
namespace dynamics = vtr::audio_dynamics;

int main() {
  const int rate = 48000;
  const auto filters = vtr::contour::prepare(rate, {.bass = 1, .treble = 0.1});

  // Holds what is around 60 Hz and louder than -48 dB there: the filters take 20 dB away.
  dynamics::config settings;
  settings.frequency_hz = 60;
  settings.amount = 1;
  settings.curve = {.threshold_db = -48, .ratio = 3, .range_db = 12};
  const auto plan = dynamics::prepare(rate, settings);
  std::array<vtr::signal_filter::section_state, 1> filter;
  std::array<dynamics::group_state, 1> control;
  std::array<dynamics::group_geometry, 1> link;
  std::array<double, 1> bands, energy;
  dynamics::processor bass;
  if (!filters || !plan ||
      !bass.bind(*plan, {.channels = 1}, {filter, control, link, bands, energy}))
    return 1;

  // guide: bind
  vtr::contour::dynamic_cascade contour;
  std::array<audio::section_state, 4> states;
  std::array<double, 1> scratch;
  if (!contour.bind(*filters, 1, {states, scratch}, 1, 10, {&bass}))
    return 1;
  // guide: end

  for (const int in_db : {-40, -30, -20, -10, 0}) {
    const double height = std::pow(10, in_db / 20.0);
    std::array<float, 480> block;
    double loudest = 0;
    for (int count = 0; count < 200; ++count) {
      for (int i = 0; i < 480; ++i)
        block[i] = float(height * std::sin(377.0 * (count * 480 + i) / rate));
      if (contour.process(block, block).why == audio::reason::failed)
        return 1;
      if (count >= 100) // it has settled
        for (const float sample : block)
          loudest = std::max(loudest, std::fabs(double(sample)));
    }
    std::printf("a bass of %3d dB: %+5.1f dB\n", in_db, 20 * std::log10(loudest / height));
  }
}
