// A level meter in the terminal: twenty times a second, a bar and a peak mark for a drum.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <string>
#include <vector>
#include <vtr/audio_meter/meter.hpp>

namespace audio = vtr::audio_meter;

// guide: bar
// -48 to 0 dB in 48 characters: `=` up to the RMS level, `|` at the peak.
std::string bar(const audio::reading& r) {
  const auto place = [](double level) {
    return std::clamp(int(48 + 20 * std::log10(level + 1e-9)), 0, 48);
  };
  std::string text(place(r.rms), '=');
  text.resize(place(r.sample_peak), ' ');
  return text + '|';
}
// guide: end

int main() {
  const int rate = 48000;
  std::vector<float> sound(rate / 2);
  for (int i = 0; i < std::ssize(sound); ++i) {
    const double t = double(i) / rate;
    sound[i] = float(0.9 * std::exp(-14 * t) * std::sin(380 * t + 25 * (1 - std::exp(-30 * t))));
  }

  std::array<audio::channel_state, 1> channel;
  audio::processor meter;
  if (!meter.bind(1, channel))
    return 1;
  // guide: loop
  for (int i = 0; i < std::ssize(sound); ++i) {
    if (!meter.process(std::span(sound).subspan(i, 1)))
      return 1;
    if ((i + 1) % (rate / 20) == 0) {
      if (const auto r = meter.read(0))
        std::printf("%.2f s %s\n", double(i + 1) / rate, bar(*r).c_str());
      meter.reset(); // the next bar starts from nothing
    }
  }
  // guide: end
}
