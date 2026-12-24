// Contour in stereo with two bands held back, the deep bass and the body above it, and one
// of them turned down while the music plays.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio_process/serial.hpp>
#include <vtr/contour/dynamics.hpp>

namespace audio = vtr::audio_process;
namespace dynamics = vtr::audio_dynamics;

// guide: held_band
// One band for two channels, with everything that it needs.
class held_band {
  std::array<vtr::signal_filter::section_state, 2> filters;
  std::array<dynamics::group_state, 1> control;
  std::array<dynamics::group_geometry, 1> link;
  std::array<double, 2> bands;
  std::array<double, 1> energy;

public:
  dynamics::processor processor;

  bool bind(const dynamics::prepared& plan) {
    return processor.bind(plan, {.channels = 2}, {filters, control, link, bands, energy})
        .has_value();
  }
  double turned_down() const { return control[0].gain_db; } // in dB
};
// guide: end

int main() {
  dynamics::config settings;
  settings.amount = 1;
  settings.curve = {.threshold_db = -48, .ratio = 3, .range_db = 12};
  settings.frequency_hz = 60;
  const auto low_plan = dynamics::prepare(48000, settings);
  settings.frequency_hz = 240;
  const auto body_plan = dynamics::prepare(48000, settings);
  const auto filters = vtr::contour::prepare(48000);
  held_band low, body;
  if (!low_plan || !body_plan || !filters || !low.bind(*low_plan) || !body.bind(*body_plan))
    return 1;

  // guide: serial
  using two_bands = audio::serial_stage<vtr::contour::dynamics_stage, 2>;
  audio::basic_cascade<two_bands> contour;
  std::array<audio::section_state, 4 * 2> states;
  std::array<double, 2> scratch;
  if (!contour.bind(*filters, 2, {states, scratch}, 1, 10,
                    two_bands({{{&low.processor}, {&body.processor}}})))
    return 1;
  // guide: end

  const auto play = [&](const char* what) { // a second of a deep tone and one above it
    std::array<float, 2 * 480> block;
    for (int count = 0; count < 100; ++count) {
      for (int i = 0; i < 480; ++i) {
        const double t = (count * 480 + i) / 48000.0;
        block[2 * i] = block[2 * i + 1] = float(0.2 * std::sin(377 * t) + 0.2 * std::sin(1508 * t));
      }
      if (contour.process(block, block).why == audio::reason::failed)
        return false;
    }
    std::printf("%-15s 60 Hz %5.1f dB, 240 Hz %5.1f dB\n", what, low.turned_down(),
                body.turned_down());
    return true;
  };
  // guide: knob
  if (!play("both held"))
    return 1;
  if (!body.processor.set_controls({.amount = 0.25}) || !play("the body less"))
    return 1;
  // guide: end
}
