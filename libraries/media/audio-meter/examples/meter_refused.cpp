// A stereo stream with a broken sample in it: the meter refuses that frame and goes on.
#include <array>
#include <cmath>
#include <cstdio>
#include <vtr/audio_meter/meter.hpp>

namespace audio = vtr::audio_meter;

int main() {
  std::array<audio::channel_state, 2> channels;
  audio::processor meter;
  if (!meter.bind(channels.size(), channels))
    return 1;

  // guide: refused
  const std::array<std::array<float, 2>, 3> frames{
      {{0.5f, 0.25f}, {0.5f, std::nanf("")}, {-0.5f, -0.25f}}};
  int number = 0;
  for (const auto& frame : frames) {
    ++number;
    const auto taken = meter.process(frame);
    if (!taken && taken.error().code == audio::error::nonfinite_input)
      std::printf("frame %d left out: no number in channel %zu\n", number, taken.error().channel);
    else if (!taken)
      return 1; // the meter is not set up for these frames
  }
  // guide: end
  if (const auto left = meter.read(0))
    std::printf("measured: %d frames, peak %.2f\n", int(left->count), left->sample_peak);
}
