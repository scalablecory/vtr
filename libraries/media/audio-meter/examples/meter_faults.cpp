// Is this recording any good? Measures both channels of one that is not.
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/audio_meter/meter.hpp>

namespace meters = vtr::audio_meter;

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
  meters::meter level(meters::stereo(48000));
  level.process(recording());

  for (const int channel : {0, 1}) {
    const auto r = level.read(channel);
    std::printf("%-5s  peak %5.1f dB  RMS %5.1f dB  offset %+.2f  above full scale %4.1f %%\n",
                channel ? "right" : "left", r.peak_db(), r.rms_db(), r.dc,
                100.0 * double(r.over_unity) / double(r.count));
  }
}
