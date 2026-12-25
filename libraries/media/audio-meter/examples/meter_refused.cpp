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
    if (!taken)
      std::printf("frame %d left out, channel %zu: %s\n", number, taken.error().channel,
                  describe(taken.error().code));
  }
  // guide: end
  if (const auto left = meter.read(0))
    std::printf("measured: %d frames, peak %.2f\n", int(left->count), left->sample_peak);
}
