// Is this recording any good? Measures both channels of one that is not.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/audio_meter/meter.hpp>

// Two seconds of stereo: the left microphone was too close, the right one's cable is bad.
std::vector<float> recording() {
  std::vector<float> sound; // left, right, left, right
  for (int i = 0; i < 96000; ++i) {
    const double voice = std::sin(0.03 * i) * std::sin(0.0002 * i);
    sound.push_back(float(1.4 * voice));
    sound.push_back(float(0.05 * voice + 0.12));
  }
  return sound;
}

int main() {
  const auto sound = recording();
  std::array<vtr::audio_meter::channel_state, 2> channels;
  vtr::audio_meter::processor meter;
  if (!meter.bind(channels.size(), channels))
    return 1;
  for (std::size_t i = 0; i < sound.size(); i += 2)
    if (!meter.process(std::span(sound).subspan(i, 2)))
      return 1;

  for (const int channel : {0, 1}) {
    const auto r = meter.read(channel);
    if (!r)
      return 1;
    std::printf("%-5s  peak %5.1f dB  RMS %5.1f dB  offset %+.2f  above full scale %4.1f %%\n",
                channel ? "right" : "left", 20 * std::log10(r->sample_peak),
                20 * std::log10(r->rms), r->dc, 100.0 * double(r->over_unity) / double(r->count));
  }
}
