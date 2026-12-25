// A level meter in the terminal: twenty times a second, a bar and a peak mark for a drum.
#include <algorithm>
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
  const auto place = [](double db) { return std::clamp(int(48 + db), 0, 48); };
  std::string text(place(r.rms_db()), '=');
  text.resize(place(r.peak_db()), ' ');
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

  // guide: loop
  audio::meter level(audio::mono(rate));
  const int block = rate / 20;
  for (int at = 0; at < std::ssize(sound); at += block) {
    level.process(std::span(sound).subspan(at, block));
    std::printf("%.2f s %s\n", double(at + block) / rate, bar(level.read(0)).c_str());
    level.reset(); // the next bar starts from nothing
  }
  // guide: end
}
