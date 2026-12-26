// A microphone gives 48000 samples a second, and a program that understands speech wants
// 16000. Why not take every third sample? Because a whistle would become a voice.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/signal_resample/resampler.hpp>

// How loud a pitch is in a sound at 16000 samples a second.
double level_db(std::span<const float> sound, double hz) {
  double a = 0, b = 0;
  for (int i = 0; i < std::ssize(sound); ++i) {
    a += sound[i] * std::sin(6.283185307 * hz * i / 16000);
    b += sound[i] * std::cos(6.283185307 * hz * i / 16000);
  }
  return 20 * std::log10(2 * std::hypot(a, b) / double(sound.size()) + 1e-9);
}

int main() {
  vtr::signal_resample::resampler<1> ears(48000, 16000); // one channel

  std::array<float, 480> microphone; // 10 ms, as they come in
  std::array<float, 160> speech;     // 10 ms, as they are wanted
  std::array<float, 160> third;
  for (int n = 0; n < 100; ++n) {
    for (int i = 0; i < 480; ++i) {
      const double t = (n * 480 + i) / 48000.0;
      // A voice at 500 Hz, and a whistle at 13000 Hz that 16000 samples cannot hold.
      microphone[i] = float(0.5 * std::sin(3141.592654 * t) + 0.3 * std::sin(81681.40899 * t));
    }
    ears.process(microphone, speech);
    for (int i = 0; i < 160; ++i)
      third[i] = microphone[3 * i];
  }
  std::printf("              500 Hz     3000 Hz\n");
  std::printf("resampled   %5.1f dB  %6.1f dB\n", level_db(speech, 500), level_db(speech, 3000));
  std::printf("every third %5.1f dB  %6.1f dB\n", level_db(third, 500), level_db(third, 3000));
}
